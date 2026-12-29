#include "NoRender.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <intrin.h>
#include <cstring>
#include <utility>

namespace mc {
namespace {

using ParticleRenderFn = void(__fastcall*)(void*, void*, float);
using ShadowPassFn = std::int64_t(__fastcall*)(void*, void*, void*);
using ShadowOverlayFn = std::int64_t(__fastcall*)(void*);
using WeatherPrecipitationCheckFn = char(__fastcall*)(void*, void*, void*);
using CloudRenderFn = char(__fastcall*)(void*, float);

constexpr const auto& kParticleRenderRvas = off::fn::ParticleRenderers;

std::array<ParticleRenderFn, kParticleRenderRvas.size()> g_particleOriginals{};
std::array<bool, kParticleRenderRvas.size()> g_particleHooked{};
std::array<bool, kParticleRenderRvas.size()> g_particleHookAttempted{};
ShadowPassFn g_shadowPassOriginal = nullptr;
ShadowOverlayFn g_shadowOverlayOriginal = nullptr;
WeatherPrecipitationCheckFn g_weatherPrecipitationCheckOriginal = nullptr;
CloudRenderFn g_cloudRenderOriginal = nullptr;
void* g_shadowPassTarget = nullptr;
void* g_shadowOverlayTarget = nullptr;
void* g_weatherPrecipitationCheckTarget = nullptr;
void* g_weatherPrecipitationCheckReturn = nullptr;
void* g_cloudRenderTarget = nullptr;
bool g_shadowPassAttempted = false;
bool g_shadowOverlayAttempted = false;
bool g_weatherPrecipitationCheckAttempted = false;
bool g_cloudRenderAttempted = false;
bool g_hookInitAttempted = false;
bool g_hookInitSucceeded = false;

std::atomic_bool g_hideParticles{false};
std::atomic_bool g_hideShadows{false};
std::atomic_bool g_hideWeather{false};
std::atomic_bool g_hideClouds{false};

template <std::size_t Index>
void __fastcall particleRenderDetour(void* particle, void* context,
                                    float partialTick)
{
    if (g_hideParticles.load(std::memory_order_relaxed))
        return;

    if (const ParticleRenderFn original = g_particleOriginals[Index])
        original(particle, context, partialTick);
}

template <std::size_t Index>
bool installParticleHook()
{
    if (g_particleHooked[Index])
        return true;
    if (g_particleHookAttempted[Index])
        return false;
    g_particleHookAttempted[Index] = true;

    void* target = reinterpret_cast<void*>(
        mem::resolve(kParticleRenderRvas[Index]));
    void* original = nullptr;
    if (!target || !hook::create(
                       target,
                       reinterpret_cast<void*>(&particleRenderDetour<Index>),
                       &original))
    {
        MC_LOG_ERROR("[NoRender] Particle render hook %zu failed (RVA 0x%llX)",
                     Index,
                     static_cast<unsigned long long>(kParticleRenderRvas[Index]));
        return false;
    }

    g_particleOriginals[Index] = reinterpret_cast<ParticleRenderFn>(original);
    g_particleHooked[Index] = true;
    return true;
}

template <std::size_t... Indices>
std::size_t installParticleHooks(std::index_sequence<Indices...>)
{
    std::size_t installed = 0;
    ((installed += installParticleHook<Indices>() ? 1u : 0u), ...);
    return installed;
}

std::int64_t __fastcall shadowPassDetour(void* renderer, void* context,
                                         void* state)
{
    if (g_hideShadows.load(std::memory_order_relaxed))
        return 0;

    return g_shadowPassOriginal
        ? g_shadowPassOriginal(renderer, context, state)
        : 0;
}

std::int64_t __fastcall shadowOverlayDetour(void* renderer)
{
    if (g_hideShadows.load(std::memory_order_relaxed))
        return 0;

    return g_shadowOverlayOriginal ? g_shadowOverlayOriginal(renderer) : 0;
}

char __fastcall weatherPrecipitationCheckDetour(void* weather,
                                               void* blockSource,
                                               void* blockPos)
{
    if (g_hideWeather.load(std::memory_order_relaxed) &&
        _ReturnAddress() == g_weatherPrecipitationCheckReturn)
        return 0;

    return g_weatherPrecipitationCheckOriginal
        ? g_weatherPrecipitationCheckOriginal(weather, blockSource, blockPos)
        : 0;
}

char __fastcall cloudRenderDetour(void* renderer, float partialTick)
{
    if (g_hideClouds.load(std::memory_order_relaxed))
        return 0;

    return g_cloudRenderOriginal
        ? g_cloudRenderOriginal(renderer, partialTick)
        : 0;
}

bool installShadowHooks()
{
    bool ok = true;

    if (!g_shadowPassAttempted)
    {
        g_shadowPassAttempted = true;
        g_shadowPassTarget = reinterpret_cast<void*>(
            mem::resolve(off::fn::LevelRendererShadowPass));
        void* original = nullptr;
        if (!g_shadowPassTarget ||
            !hook::create(g_shadowPassTarget,
                          reinterpret_cast<void*>(&shadowPassDetour),
                          &original))
        {
            MC_LOG_ERROR("[NoRender] shadow_front/back hook failed");
            g_shadowPassTarget = nullptr;
            ok = false;
        }
        else
        {
            g_shadowPassOriginal = reinterpret_cast<ShadowPassFn>(original);
        }
    }

    if (!g_shadowOverlayAttempted)
    {
        g_shadowOverlayAttempted = true;
        g_shadowOverlayTarget = reinterpret_cast<void*>(
            mem::resolve(off::fn::LevelRendererShadowOverlay));
        void* original = nullptr;
        if (!g_shadowOverlayTarget ||
            !hook::create(g_shadowOverlayTarget,
                          reinterpret_cast<void*>(&shadowOverlayDetour),
                          &original))
        {
            MC_LOG_ERROR("[NoRender] shadow_overlay hook failed");
            g_shadowOverlayTarget = nullptr;
            ok = false;
        }
        else
        {
            g_shadowOverlayOriginal = reinterpret_cast<ShadowOverlayFn>(original);
        }
    }

    return ok;
}

bool installWeatherPrecipitationCheckHook()
{
    if (g_weatherPrecipitationCheckAttempted)
        return g_weatherPrecipitationCheckTarget != nullptr;
    g_weatherPrecipitationCheckAttempted = true;
    g_weatherPrecipitationCheckTarget = reinterpret_cast<void*>(
        mem::resolve(off::fn::WeatherPrecipitationAllowed));
    g_weatherPrecipitationCheckReturn = reinterpret_cast<void*>(
        mem::resolve(off::fn::WeatherRendererPrecipitationCheckReturn));
    void* original = nullptr;
    if (!g_weatherPrecipitationCheckTarget ||
        !g_weatherPrecipitationCheckReturn ||
        !hook::create(g_weatherPrecipitationCheckTarget,
                      reinterpret_cast<void*>(&weatherPrecipitationCheckDetour),
                      &original))
    {
        MC_LOG_ERROR("[NoRender] rain/snow render gate hook failed");
        g_weatherPrecipitationCheckTarget = nullptr;
        g_weatherPrecipitationCheckReturn = nullptr;
        return false;
    }

    g_weatherPrecipitationCheckOriginal =
        reinterpret_cast<WeatherPrecipitationCheckFn>(original);
    return true;
}

bool installCloudHook()
{
    if (g_cloudRenderAttempted)
        return g_cloudRenderTarget != nullptr;
    g_cloudRenderAttempted = true;
    g_cloudRenderTarget = reinterpret_cast<void*>(
        mem::resolve(off::fn::LevelRendererRenderClouds));
    void* original = nullptr;
    if (!g_cloudRenderTarget ||
        !hook::create(g_cloudRenderTarget,
                      reinterpret_cast<void*>(&cloudRenderDetour),
                      &original))
    {
        MC_LOG_ERROR("[NoRender] cloud render hook failed");
        g_cloudRenderTarget = nullptr;
        return false;
    }

    g_cloudRenderOriginal = reinterpret_cast<CloudRenderFn>(original);
    return true;
}

// The renderer recalculates the normalized FOG_CONTROL pair immediately
// before uploading PerFrameConstants. Leave fog colour and distance alone.
using FogFn = void(__fastcall*)(void*, void*, uintptr_t, float);
FogFn g_fogOriginal = nullptr;
std::atomic_bool g_hideFog{false};
constexpr uintptr_t kFog = 0x304960;

void __fastcall computeFog(void* renderer, void* context, uintptr_t arg, float partialTick)
{
    g_fogOriginal(renderer, context, arg, partialTick);
    if (g_hideFog.load(std::memory_order_relaxed))
    {
        constexpr float range[] = {2.f, 3.f};
        mem::rawWrite(reinterpret_cast<uintptr_t>(renderer) + 0x2424, range, sizeof(range));
    }
}

void installFogHook()
{
    constexpr unsigned char signature[] = {0x48,0x8B,0xC4,0x55,0x53,0x57,0x48,0x8D,0x68,0xA1};
    const auto address = mem::resolve(kFog);
    unsigned char bytes[sizeof(signature)]{};
    if (!mem::rawRead(bytes, address, sizeof(bytes)) ||
        std::memcmp(bytes, signature, sizeof(bytes)) ||
        !hook::create(reinterpret_cast<void*>(address), reinterpret_cast<void*>(&computeFog),
                      reinterpret_cast<void**>(&g_fogOriginal)))
    {
        g_fogOriginal = nullptr;
        MC_LOG_ERROR("[NoRender] fog hook unavailable");
    }
    else
        MC_LOG("[NoRender] FOG_CONTROL hook active");
}

void ensureHooks(bool particles, bool shadows, bool weather, bool clouds, bool fog)
{
    if (!particles && !shadows && !weather && !clouds && !fog)
        return;

    if (!g_hookInitAttempted)
    {
        g_hookInitAttempted = true;
        g_hookInitSucceeded = hook::initialize();
        if (!g_hookInitSucceeded)
            MC_LOG_ERROR("[NoRender] MinHook initialization failed");
    }
    if (!g_hookInitSucceeded)
        return;

    if (particles)
    {
        const std::size_t installed = installParticleHooks(
            std::make_index_sequence<kParticleRenderRvas.size()>{});
        MC_LOG("[NoRender] Particle render hooks active: %zu/%zu",
               installed, kParticleRenderRvas.size());
    }

    if (shadows)
        installShadowHooks();

    if (weather)
        installWeatherPrecipitationCheckHook();

    if (clouds)
        installCloudHook();
    if (fog && !g_fogOriginal)
        installFogHook();
}

void syncOptions(bool moduleEnabled, bool particles, bool shadows,
                 bool weather, bool clouds, bool fog)
{
    const bool hideParticles = moduleEnabled && particles;
    const bool hideShadows = moduleEnabled && shadows;
    const bool hideWeather = moduleEnabled && weather;
    const bool hideClouds = moduleEnabled && clouds;
    g_hideParticles.store(hideParticles, std::memory_order_relaxed);
    g_hideShadows.store(hideShadows, std::memory_order_relaxed);
    g_hideWeather.store(hideWeather, std::memory_order_relaxed);
    g_hideClouds.store(hideClouds, std::memory_order_relaxed);
    g_hideFog.store(moduleEnabled && fog, std::memory_order_relaxed);
    ensureHooks(hideParticles, hideShadows, hideWeather, hideClouds, moduleEnabled && fog);
}

}

NoRender::NoRender()
    : Module("NoRender", "Hides selected world rendering effects", Category::Visuals, 0)
{
    markHasSettings();
}

void NoRender::onEnable()
{
    syncOptions(true, particles_, shadows_, weather_, clouds_, fog_);
}

void NoRender::onDisable()
{
    syncOptions(false, particles_, shadows_, weather_, clouds_, fog_);
}

void NoRender::onShutdown()
{
    g_hideParticles.store(false, std::memory_order_relaxed);
    g_hideShadows.store(false, std::memory_order_relaxed);
    g_hideWeather.store(false, std::memory_order_relaxed);
    g_hideClouds.store(false, std::memory_order_relaxed);

    for (std::size_t i = 0; i < g_particleHooked.size(); ++i)
    {
        if (!g_particleHooked[i])
            continue;

        hook::remove(reinterpret_cast<void*>(mem::resolve(kParticleRenderRvas[i])));
        g_particleHooked[i] = false;
        g_particleHookAttempted[i] = false;
        g_particleOriginals[i] = nullptr;
    }

    if (g_shadowPassTarget)
    {
        hook::remove(g_shadowPassTarget);
        g_shadowPassTarget = nullptr;
        g_shadowPassOriginal = nullptr;
        g_shadowPassAttempted = false;
    }

    if (g_shadowOverlayTarget)
    {
        hook::remove(g_shadowOverlayTarget);
        g_shadowOverlayTarget = nullptr;
        g_shadowOverlayOriginal = nullptr;
        g_shadowOverlayAttempted = false;
    }

    if (g_weatherPrecipitationCheckTarget)
    {
        hook::remove(g_weatherPrecipitationCheckTarget);
        g_weatherPrecipitationCheckTarget = nullptr;
        g_weatherPrecipitationCheckReturn = nullptr;
        g_weatherPrecipitationCheckOriginal = nullptr;
        g_weatherPrecipitationCheckAttempted = false;
    }

    g_hideFog.store(false, std::memory_order_relaxed);
    if (g_fogOriginal)
    {
        hook::remove(reinterpret_cast<void*>(mem::resolve(kFog)));
        g_fogOriginal = nullptr;
    }
    if (g_cloudRenderTarget)
    {
        hook::remove(g_cloudRenderTarget);
        g_cloudRenderTarget = nullptr;
        g_cloudRenderOriginal = nullptr;
        g_cloudRenderAttempted = false;
    }
    g_hookInitAttempted = false;
    g_hookInitSucceeded = false;
}

void NoRender::drawSettings()
{
    bool changed = false;
    changed |= widgets::Checkbox("Hide Particles##nr", &particles_);
    changed |= widgets::Checkbox("Hide Shadows##nr", &shadows_);
    changed |= widgets::Checkbox("Hide Rain/Snow##nr", &weather_);
    changed |= widgets::Checkbox("Hide Clouds##nr", &clouds_);

    changed |= widgets::Checkbox("No render fog##nr", &fog_);

    if (changed)
        syncOptions(enabled(), particles_, shadows_, weather_, clouds_, fog_);
}

MC_REGISTER_MODULE(NoRender);

}
