#include "Render/DX11.hpp"
#include "Render/FrameStats.hpp"
#include "Render/FramePacing.hpp"
#include "Render/OverlayTiming.hpp"
#include "Features/ReplayCapture.hpp"

#include "Config/Config.hpp"
#include "Framework/Hook.hpp"
#include "Framework/FrameReads.hpp"
#include "Framework/Log.hpp"
#include "Framework/stb_image.h"
#include "Features/ECS/ECS.hpp"
#include "Features/Rotation.hpp"
#include "Features/RotationHelper.hpp"
#include "Framework/Sound.hpp"
#include "GUI/Menu.hpp"
#include "GUI/StartScreen.hpp"
#include "SDK/UI/MainMenuActions.hpp"
#include "GUI/Theme.hpp"
#include "Input/InputSystem.hpp"
#include "Input/KeySnapshot.hpp"
#include "Modules/ModuleManager.hpp"
#include "Modules/impl/Interface/Interface.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"
#include "Render/BlurHelper/MotionTiming.hpp"
#include "Render/EffectSprites.hpp"
#include "Render/ItemIcons.hpp"
#include "Render/NativeFont.hpp"
#include "Render/ResourceSprites.hpp"
#include "Render/D2D/D2D.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/World/LocalCape.hpp"
#include "resource.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include "Render/ArrayBloom.hpp"
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mc::dx11 {

static HMODULE g_module = nullptr;

void setModule(void* moduleHandle)
{
    g_module = static_cast<HMODULE>(moduleHandle);
}

void* moduleHandle()
{
    return g_module;
}

static ImFont* sehLoadFont(ImFontAtlas* fonts, void* data, int size, float px)
{
    __try
    {
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        cfg.SizePixels = px;
        return fonts->AddFontFromMemoryTTF(data, size, px, &cfg);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

static ImFont* g_hudFont = nullptr;
static ImFont* g_gameFont = nullptr;
static ImFont* g_gameFontBold = nullptr;
static ImFont* g_riseFont = nullptr;
static ImFont* g_chatMojangles[2]{};

ImFont* chatMojangles(bool bold)
{
    if (ImFont* font = g_chatMojangles[bold])
        return font;
    return bold ? g_gameFontBold : g_gameFont;
}

ImFont* hudFont()
{
    return g_hudFont;
}

// Mojangles (fuente Minecraft) — la usa el PlayerList (TAB).
ImFont* gameFont()
{
    return g_gameFont;
}

ImFont* gameFontBold()
{
    return g_gameFontBold;
}

// Product Sans regular — la usa el estilo Rise (como Rise real).
ImFont* riseFont()
{
    return g_riseFont;
}

ImFont* nativeFont(bool textShadow)
{
    return textShadow ? nativefont::shadow() : nativefont::regular();
}

static void LoadAllFonts(ImFontAtlas* fonts)
{
    if (!g_module)
        return;

    struct FontEntry
    {
        int id;
        const char* name;
    };

    static const FontEntry entries[] = {
        {IDR_ROBOTO, "Roboto"},
        {IDR_COMFORTAA, "Comfortaa"},
        {IDR_COMFORTAA_BOLD, "Comfortaa-Bold"},
        {IDR_MOJANGLES, "Mojangles"},
        {IDR_MOJANGLES_BOLD, "Mojangles-Bold"},
        {IDR_OPEN_SANS, "Open-Sans"},
        {IDR_OPEN_SANS_BOLD, "Open-Sans-Bold"},
        {IDR_PRODUCT_SANS, "Product-Sans"},
        {IDR_PRODUCT_SANS_BOLD, "Product-Sans-Bold"},
        {IDR_SF_PRO, "SF-Pro"},
        {IDR_SF_PRO_BOLD, "SF-Pro-Bold"},
        {IDR_SARABUN, "Sarabun"},
    };

    for (const FontEntry& fe : entries)
    {
        HRSRC res = FindResourceW(g_module, MAKEINTRESOURCEW(fe.id), RT_RCDATA);
        if (!res)
        {
            MC_LOG_ERROR("[Font] %s: resource not found", fe.name);
            continue;
        }
        HGLOBAL hg = LoadResource(g_module, res);
        if (!hg)
        {
            MC_LOG_ERROR("[Font] %s: LoadResource failed", fe.name);
            continue;
        }
        DWORD fsize = SizeofResource(g_module, res);
        void* data = LockResource(hg);
        if (!data || !fsize)
        {
            MC_LOG_ERROR("[Font] %s: null data or size", fe.name);
            continue;
        }

        ImFont* loaded = sehLoadFont(fonts, data, (int)fsize, 16.0f);
        if (loaded)
        {
            if (fe.id == IDR_MOJANGLES)
                g_gameFont = loaded;
            else if (fe.id == IDR_MOJANGLES_BOLD)
                g_gameFontBold = loaded;
            MC_LOG("[Font] %s: OK (%lu bytes)", fe.name, fsize);
        }
        else
            MC_LOG_ERROR("[Font] %s: FAILED (%lu bytes) - corrupted TTF?", fe.name, fsize);
    }

    // Copia grande del Product Sans Bold para widgets HUD (ArrayList estilo
    // Solstice): el atlas base es de 16px y escalado a ~25px se ve suave;
    // esta copia horneada a 26px se ve crujiente en ese rango.
    {
        HRSRC res = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_PRODUCT_SANS_BOLD), RT_RCDATA);
        if (res)
        {
            HGLOBAL hg = LoadResource(g_module, res);
            if (hg)
            {
                DWORD fsize = SizeofResource(g_module, res);
                void* data = LockResource(hg);
                if (data && fsize)
                {
                    g_hudFont = sehLoadFont(fonts, data, (int)fsize, 26.0f);
                    if (g_hudFont)
                        MC_LOG("[Font] Product-Sans-Bold-26: OK (hud font)");
                    else
                        MC_LOG_ERROR("[Font] Product-Sans-Bold-26: FAILED");
                }
            }
        }
    }

    // Product Sans regular a 16px — la usa el estilo Rise (font oficial de Rise).
    {
        HRSRC res = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_PRODUCT_SANS), RT_RCDATA);
        if (res)
        {
            HGLOBAL hg = LoadResource(g_module, res);
            if (hg)
            {
                DWORD fsize = SizeofResource(g_module, res);
                void* data = LockResource(hg);
                if (data && fsize)
                {
                    g_riseFont = sehLoadFont(fonts, data, (int)fsize, 16.0f);
                    if (g_riseFont)
                        MC_LOG("[Font] Product-Sans-16: OK (rise font)");
                    else
                        MC_LOG_ERROR("[Font] Product-Sans-16: FAILED");
                }
            }
        }
    }

    if (nativefont::load(fonts))
    {
        g_chatMojangles[0] = nativefont::addChatFont(fonts, false, g_gameFont);
        g_chatMojangles[1] = nativefont::addChatFont(fonts, true, g_gameFontBold);
    }

    MC_LOG("[Font] Atlas: %zu fonts loaded", fonts->Fonts.size());
}
typedef HRESULT(__stdcall* PresentFunc)(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
typedef HRESULT(__stdcall* Present1Func)(IDXGISwapChain1* pSwapChain, UINT SyncInterval, UINT Flags,
                                         const DXGI_PRESENT_PARAMETERS* pPresentParameters);
typedef HRESULT(__stdcall* ResizeBuffersFunc)(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height,
                                              DXGI_FORMAT NewFormat, UINT SwapChainFlags);

static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;

void* d3dDevice() { return g_pd3dDevice; }
void* d3dContext() { return g_pd3dDeviceContext; }
static IDXGISwapChain* g_pSwapChain = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
static D3D11_TEXTURE2D_DESC g_backBufferDesc{};
static ID3D11RenderTargetView* g_originalRenderTargetView = nullptr;
static ID3D11DepthStencilView* g_originalDepthStencilView = nullptr;
static bool g_Initialized = false;
static PresentFunc oPresent = nullptr;
static Present1Func oPresent1 = nullptr;
static ResizeBuffersFunc oResizeBuffers = nullptr;
static void** g_pSwapChainVTable = nullptr;
static HWND g_Hwnd = nullptr;
static float g_DisplayWidth = 0;
static float g_DisplayHeight = 0;
static ID3D11ShaderResourceView* g_startupGlowSrv = nullptr;
static bool g_startupGlowAttempted = false;
static void** g_present1VTable = nullptr;
static thread_local FrameMeter g_frames;
static thread_local uint64_t g_presented = 0;
static thread_local bool g_inPresent = false;
static OverlayTiming g_overlayTiming;

float presentedFps() { return g_frames.fps; }
uint64_t presentedFrames() { return g_presented; }
bool present1Installed() { return g_present1VTable != nullptr; }

static void createStartupGlow()
{
    if (g_startupGlowAttempted || !g_pd3dDevice || !g_module)
        return;
    g_startupGlowAttempted = true;

    HRSRC resource = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_STARTUP_IMAGE), RT_RCDATA);
    if (!resource)
        return;
    HGLOBAL loaded = LoadResource(g_module, resource);
    if (!loaded)
        return;
    const DWORD byteCount = SizeofResource(g_module, resource);
    const auto* encoded = static_cast<const stbi_uc*>(LockResource(loaded));
    if (!loaded || !encoded || byteCount == 0 || byteCount > INT_MAX)
        return;

    int srcWidth = 0, srcHeight = 0, channels = 0;
    stbi_uc* source = stbi_load_from_memory(encoded, static_cast<int>(byteCount),
                                            &srcWidth, &srcHeight, &channels, 4);
    if (!source || srcWidth <= 0 || srcHeight <= 0)
    {
        if (source)
            stbi_image_free(source);
        MC_LOG_ERROR("[Welcome] Could not decode startup image for colored glow");
        return;
    }

    constexpr int downsample = 4;
    const int width = (srcWidth + downsample - 1) / downsample;
    const int height = (srcHeight + downsample - 1) / downsample;
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<float> pixels(pixelCount * 4, 0.0f);
    std::vector<float> temp(pixelCount * 4, 0.0f);

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            float premulR = 0.0f, premulG = 0.0f, premulB = 0.0f, alpha = 0.0f;
            int samples = 0;
            for (int sy = y * downsample; sy < std::min(srcHeight, (y + 1) * downsample); ++sy)
            {
                for (int sx = x * downsample; sx < std::min(srcWidth, (x + 1) * downsample); ++sx)
                {
                    const stbi_uc* pixel = source + (static_cast<size_t>(sy) * srcWidth + sx) * 4;
                    const float a = pixel[3] / 255.0f;
                    premulR += pixel[0] / 255.0f * a;
                    premulG += pixel[1] / 255.0f * a;
                    premulB += pixel[2] / 255.0f * a;
                    alpha += a;
                    ++samples;
                }
            }

            const size_t index = (static_cast<size_t>(y) * width + x) * 4;
            const float invSamples = samples > 0 ? 1.0f / samples : 0.0f;
            pixels[index + 0] = premulR * invSamples;
            pixels[index + 1] = premulG * invSamples;
            pixels[index + 2] = premulB * invSamples;
            pixels[index + 3] = alpha * invSamples;
        }
    }
    stbi_image_free(source);

    constexpr int radius = 9;
    constexpr float sigma = 4.2f;
    float weights[radius * 2 + 1]{};
    float weightSum = 0.0f;
    for (int i = -radius; i <= radius; ++i)
    {
        const float weight = std::exp(-(i * i) / (2.0f * sigma * sigma));
        weights[i + radius] = weight;
        weightSum += weight;
    }
    for (float& weight : weights)
        weight /= weightSum;

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const size_t out = (static_cast<size_t>(y) * width + x) * 4;
            for (int channel = 0; channel < 4; ++channel)
            {
                float value = 0.0f;
                for (int k = -radius; k <= radius; ++k)
                {
                    const int sx = std::clamp(x + k, 0, width - 1);
                    value += pixels[(static_cast<size_t>(y) * width + sx) * 4 + channel] *
                             weights[k + radius];
                }
                temp[out + channel] = value;
            }
        }
    }
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const size_t out = (static_cast<size_t>(y) * width + x) * 4;
            for (int channel = 0; channel < 4; ++channel)
            {
                float value = 0.0f;
                for (int k = -radius; k <= radius; ++k)
                {
                    const int sy = std::clamp(y + k, 0, height - 1);
                    value += temp[(static_cast<size_t>(sy) * width + x) * 4 + channel] *
                             weights[k + radius];
                }
                pixels[out + channel] = value;
            }
        }
    }

    std::vector<uint8_t> rgba(pixelCount * 4, 0);
    for (size_t i = 0; i < pixelCount; ++i)
    {
        const float blurredAlpha = pixels[i * 4 + 3];
        const float alpha = std::clamp(blurredAlpha * 2.3f, 0.0f, 0.88f);
        const float invAlpha = blurredAlpha > 0.0001f ? 1.0f / blurredAlpha : 0.0f;
        rgba[i * 4 + 0] = static_cast<uint8_t>(std::clamp(pixels[i * 4 + 0] * invAlpha, 0.0f, 1.0f) * 255.0f);
        rgba[i * 4 + 1] = static_cast<uint8_t>(std::clamp(pixels[i * 4 + 1] * invAlpha, 0.0f, 1.0f) * 255.0f);
        rgba[i * 4 + 2] = static_cast<uint8_t>(std::clamp(pixels[i * 4 + 2] * invAlpha, 0.0f, 1.0f) * 255.0f);
        rgba[i * 4 + 3] = static_cast<uint8_t>(alpha * 255.0f);
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = rgba.data();
    init.SysMemPitch = static_cast<UINT>(width * 4);

    ID3D11Texture2D* texture = nullptr;
    if (SUCCEEDED(g_pd3dDevice->CreateTexture2D(&desc, &init, &texture)) && texture)
    {
        if (SUCCEEDED(g_pd3dDevice->CreateShaderResourceView(texture, nullptr,
                                                             &g_startupGlowSrv)))
            MC_LOG("[Welcome] Pixel-colored startup glow created (%dx%d)", width, height);
        texture->Release();
    }
}

static void renderWelcomeAnimation()
{
    static double startedAt = -1.0;
    const double now = ImGui::GetTime();
    if (startedAt < 0.0)
    {
        startedAt = now;
        sound::playStartup();
    }

    const float age = static_cast<float>(now - startedAt);
    constexpr float kProgressDuration = 2.3f;
    constexpr float kExitDuration = 0.82f;
    constexpr float kDuration = kProgressDuration + kExitDuration;
    if (age >= kDuration)
        return;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x < 400.0f || display.y < 200.0f)
        return;

    const float enter = std::clamp(age / 0.62f, 0.0f, 1.0f);
    const float ease = 1.0f - std::pow(1.0f - enter, 3.0f);
    const float exitT = std::clamp((age - kProgressDuration) / kExitDuration, 0.0f, 1.0f);
    const float exitEase = exitT <= 0.0f ? 0.0f
        : (exitT >= 1.0f ? 1.0f
           : (exitT < 0.5f
                ? 0.5f * std::pow(2.0f, 20.0f * exitT - 10.0f)
                : 1.0f - 0.5f * std::pow(2.0f, -20.0f * exitT + 10.0f)));
    const float fade = 1.0f - exitT;
    const float alpha = ease * fade;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const ImVec2 screenMax(display.x, display.y);
    const int overlayAlpha = static_cast<int>(247.0f * alpha);
    draw->AddRectFilled(ImVec2(0.0f, 0.0f), screenMax,
                        IM_COL32(5, 7, 12, overlayAlpha));

    // Layered low-alpha circles make a soft, theme-aware backdrop for the
    // transparent logo asset while the full-screen overlay is active.
    const ImVec2 center(display.x * 0.5f, display.y * 0.47f);
    const float maxRadius = std::min(display.x, display.y) * 0.48f;
    for (int i = 18; i >= 1; --i)
    {
        const float t = static_cast<float>(i) / 18.0f;
        const ImVec4 c = theme::AccentAt4(static_cast<float>(i) * 13.0f, age * 30.0f);
        const ImU32 color = ImGui::ColorConvertFloat4ToU32(
            ImVec4(c.x, c.y, c.z, (1.0f - t) * 0.035f * alpha));
        draw->AddCircleFilled(center, maxRadius * t, color, 64);
    }

    // Slow-moving, theme-tinted motes and expanding rings add depth without
    // turning the splash into a clickable window.
    for (int i = 0; i < 26; ++i)
    {
        const float phase = std::fmod(age * (0.10f + (i % 5) * 0.012f) + i * 0.173f, 1.0f);
        const float drift = std::sin(age * 0.8f + i * 1.7f) * display.x * 0.035f;
        const float x = std::fmod((i * 127.0f + drift + display.x), display.x);
        const float y = display.y * (1.0f - phase);
        const ImVec4 mote = theme::AccentAt4(x, y);
        const float moteAlpha = (0.12f + 0.15f * std::sin(age * 2.0f + i)) * alpha;
        draw->AddCircleFilled(ImVec2(x, y), 1.2f + (i % 3) * 0.55f,
            ImGui::ColorConvertFloat4ToU32(
                ImVec4(mote.x, mote.y, mote.z, std::clamp(moteAlpha, 0.02f, 0.28f))), 12);
    }
    for (int ring = 0; ring < 3; ++ring)
    {
        const float radius = maxRadius * (0.30f + 0.06f * ring +
            0.025f * std::sin(age * 2.3f + ring));
        const ImVec4 color = theme::AccentAt4(radius, age * 25.0f);
        draw->AddCircle(center, radius, ImGui::ColorConvertFloat4ToU32(
            ImVec4(color.x, color.y, color.z, 0.10f * alpha)), 96, 1.0f);
    }

    // The bundled image is a 1936x375 transparent panorama. Preserve its
    // aspect ratio and fit it to the viewport instead of cropping the logo.
    constexpr float imageAspect = 1936.0f / 375.0f;
    const float maxImageWidth = display.x * 0.94f;
    const float maxImageHeight = display.y * 0.58f;
    float imageWidth = maxImageWidth;
    float imageHeight = imageWidth / imageAspect;
    if (imageHeight > maxImageHeight)
    {
        imageHeight = maxImageHeight;
        imageWidth = imageHeight * imageAspect;
    }
    const float imageScale = (0.88f + 0.12f * ease) *
                             (1.0f + 0.008f * std::sin(age * 2.4f));
    imageWidth *= imageScale;
    imageHeight *= imageScale;
    const float imageBob = std::sin(age * 1.8f) * 4.0f * (1.0f - exitT);
    const ImVec2 imageMin((display.x - imageWidth) * 0.5f,
                          center.y - imageHeight * 0.5f - (1.0f - ease) * 28.0f + imageBob -
                              exitEase * (display.y + imageHeight));
    const ImVec2 imageMax(imageMin.x + imageWidth, imageMin.y + imageHeight);
    if (void* image = resources::srv(IDR_STARTUP_IMAGE))
    {
        if (!g_startupGlowSrv)
            createStartupGlow();
        if (g_startupGlowSrv)
        {
            const float pulse = 0.78f + 0.22f * std::sin(age * 3.2f);
            const float glowMargin = std::min(display.x, display.y) * 0.035f;
            draw->AddImage(ImTextureRef(g_startupGlowSrv),
                ImVec2(imageMin.x - glowMargin, imageMin.y - glowMargin),
                ImVec2(imageMax.x + glowMargin, imageMax.y + glowMargin),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                IM_COL32(255, 255, 255, static_cast<int>(150.0f * alpha * pulse)));
            draw->AddImage(ImTextureRef(g_startupGlowSrv),
                ImVec2(imageMin.x - glowMargin * 0.45f, imageMin.y - glowMargin * 0.45f),
                ImVec2(imageMax.x + glowMargin * 0.45f, imageMax.y + glowMargin * 0.45f),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                IM_COL32(255, 255, 255, static_cast<int>(115.0f * alpha * pulse)));
        }
        draw->AddImage(ImTextureRef(image), imageMin, imageMax,
                       ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                       IM_COL32(255, 255, 255, static_cast<int>(255.0f * alpha)));
    }

    ImFont* font = g_riseFont ? g_riseFont : ImGui::GetFont();
    const char* loading = age < kProgressDuration ? "INITIALIZING AZYRE" : "AZYRE IS READY";
    const ImVec2 textSize = font->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, loading);
    const ImVec2 textPos((display.x - textSize.x) * 0.5f,
                         imageMax.y + display.y * 0.055f);
    draw->AddText(font, 13.0f, textPos,
                  IM_COL32(220, 225, 236, static_cast<int>(225.0f * alpha)), loading);

    const float barWidth = std::min(280.0f, display.x * 0.32f);
    const ImVec2 barMin((display.x - barWidth) * 0.5f, textPos.y + 29.0f);
    const ImVec2 barMax(barMin.x + barWidth, barMin.y + 3.0f);
    draw->AddRectFilled(barMin, barMax,
                        IM_COL32(255, 255, 255, static_cast<int>(34.0f * alpha)), 2.0f);
    const float progress = std::clamp(age / kProgressDuration, 0.0f, 1.0f);
    const float easedProgress = 1.0f - std::pow(1.0f - progress, 2.2f);
    draw->AddRectFilled(barMin,
        ImVec2(barMin.x + barWidth * easedProgress, barMax.y),
        theme::AccentAtU32(center.x, center.y, 0.95f * alpha), 2.0f);
}

// --- Unlock FPS (DXGI) ---
static std::atomic<bool> g_unlockFps{false};
static std::atomic<bool> g_allowTearing{true};

void setUnlockFps(bool v) { g_unlockFps.store(v, std::memory_order_relaxed); }
bool unlockFps() { return g_unlockFps.load(std::memory_order_relaxed); }
void setAllowTearing(bool v) { g_allowTearing.store(v, std::memory_order_relaxed); }
bool allowTearing() { return g_allowTearing.load(std::memory_order_relaxed); }

static float swapchainRefreshHzFor(IDXGISwapChain* swapChain)
{
    if (!swapChain)
        return 0.0f;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc)))
        return 0.0f;
    if (desc.BufferDesc.RefreshRate.Denominator == 0)
        return 0.0f;
    float hz = (float)desc.BufferDesc.RefreshRate.Numerator /
               (float)desc.BufferDesc.RefreshRate.Denominator;
    // En swapchains de composicion (UWP XAML) el refresh del desc suele
    // venir 0/0 o un valor sentinela: solo se reporta si es creible.
    if (hz < 20.0f || hz > 500.0f)
        return 0.0f;
    return hz;
}

static bool swapchainTearingSupportedFor(IDXGISwapChain* swapChain)
{
    if (!swapChain)
        return false;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc)))
        return false;
    return desc.Windowed && (desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
}

float swapchainRefreshHz()
{
    return swapchainRefreshHzFor(g_pSwapChain);
}

bool swapchainTearingSupported()
{
    return swapchainTearingSupportedFor(g_pSwapChain);
}

// The game can use either entry point. Keep its queue depth and never
// manufacture a successful Present when the compositor refuses a frame.
static void applyPresentPolicy(IDXGISwapChain* chain, UINT& sync, UINT& flags)
{
    if (!unlockFps())
        return;
    sync = 0;
    if (allowTearing() && swapchainTearingSupportedFor(chain))
        flags |= DXGI_PRESENT_ALLOW_TEARING;
    else
        flags &= ~DXGI_PRESENT_ALLOW_TEARING;
}

static void CreateRenderTarget(IDXGISwapChain* pSwapChain)
{
    MC_LOG("[DX11] Creating render target view...");

    if (g_mainRenderTargetView)
    {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }

    ID3D11Texture2D* pBackBuffer = nullptr;
    HRESULT hr = pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBackBuffer);
    if (FAILED(hr))
    {
        MC_LOG_ERROR("[ERROR] Failed to get back buffer: 0x%08X", hr);
        return;
    }

    pBackBuffer->GetDesc(&g_backBufferDesc);
    hr = g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();

    if (FAILED(hr))
    {
        MC_LOG_ERROR("[ERROR] Failed to create render target view: 0x%08X", hr);
        return;
    }

    MC_LOG("[DX11] Render target view created: 0x%p", g_mainRenderTargetView);
}

// ---------------------------------------------------------------------------
static void renderQuadToCurrentRT(ID3D11ShaderResourceView* srv, UINT w, UINT h)
{
    if (!srv || w == 0 || h == 0)
        return;

    ImDrawList* dl = IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData());
    dl->PushClipRectFullScreen();
    dl->AddImage(ImTextureRef((void*)srv), ImVec2(0.0f, 0.0f), ImVec2((float)w, (float)h));
    dl->PopClipRect();

    ImDrawData dd{};
    dd.Valid = true;
    dd.FrameCount = ImGui::GetFrameCount();
    dd.TotalIdxCount = dl->IdxBuffer.Size;
    dd.TotalVtxCount = dl->VtxBuffer.Size;
    dd.CmdLists.push_back(dl);
    dd.DisplayPos = ImVec2(0.0f, 0.0f);
    dd.DisplaySize = ImVec2((float)w, (float)h);
    dd.FramebufferScale = ImVec2(1.0f, 1.0f);
    dd.OwnerViewport = ImGui::GetMainViewport();
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    dd.CmdListsCount = 1;
#endif

    ImGui_ImplDX11_RenderDrawData(&dd);

    dd.CmdLists.clear();
    IM_DELETE(dl);
}

// Cursor del sistema visible con nuestro menu cerrado y la ventana del
// juego enfocada = una pantalla del JUEGO abierta (inventario, contenedor,
// chat, pause): el frame se presenta por el path de composicion XAML. Con
// el foco en otra ventana (alt-tab) el cursor tambien es visible pero no
// hay pantalla del juego — no hay que congelar nada.
//
// Cualquier panel propio que capture input (menu INSERT, editor de HUD,
// chat custom) cuenta como UI nuestra: el overlay DEBE seguir presentandose
// o el panel queda invisible mientras el juego esta sordo a mouse y rueda.
// uiCapture() es justo eso: panel propio abierto sin menu visible.
//
// Solo aplica DENTRO de un mundo (localFound): en el menu principal del
// juego la captura completa del backbuffer es la via probada (los logs
// "Clone capture ok" nacen ahi) y es la unica fuente de blur para los
// widgets — sin esto el blur solo existia "donde hay world".
static bool gameScreenOpen()
{
    if (!Game::get().localFound())
        return false; // menus del juego sin mundo: pipeline completo
    if (mc::menu::visible() || mc::menu::hudEditing() || mc::menu::uiCapture())
        return false;
    if (g_Hwnd && GetForegroundWindow() != g_Hwnd)
        return false;
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci))
        return true;
    return (ci.flags & CURSOR_SHOWING) != 0;
}

// Overlay envenenado: la recuperacion de la guardia fallo tambien — el hook
// queda en passthrough limpio (sin re-init en cascada), el juego sigue vivo.
static bool g_overlayDead = false;

static void presentBody(IDXGISwapChain* pSwapChain)
{
    if (g_overlayDead)
        return;

    if (!g_Initialized)
    {
        MC_LOG("[VTable] ========================================");
        MC_LOG("[VTable] First Present call - Initializing ImGui");
        MC_LOG("[VTable] ========================================");

        HRESULT hr = pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_pd3dDevice);
        if (SUCCEEDED(hr))
        {
            g_pd3dDevice->GetImmediateContext(&g_pd3dDeviceContext);
            g_pSwapChain = pSwapChain;

            DXGI_SWAP_CHAIN_DESC desc;
            pSwapChain->GetDesc(&desc);
            g_DisplayWidth = (float)desc.BufferDesc.Width;
            g_DisplayHeight = (float)desc.BufferDesc.Height;
            g_Hwnd = desc.OutputWindow;
            MC_LOG("[VTable] Display size: %.0f x %.0f | HWND: 0x%p", g_DisplayWidth, g_DisplayHeight, g_Hwnd);

            CreateRenderTarget(pSwapChain);

            mc::blur::init(g_pd3dDevice, g_pd3dDeviceContext, pSwapChain);
            mc::blur::setDisplaySize(g_DisplayWidth, g_DisplayHeight);

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            mc::theme::apply();
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            io.ConfigDebugHighlightIdConflicts = false;
            // Input legacy por polling (MousePos/MouseDown directos + eventos
            // de wheel): la Trickling Rule difiere el evento de wheel cada
            // vez que hay un MousePos previo en la cola (i.e. cualquier
            // micro-movimiento del mouse mientras scrolleas) y lo muere de
            // inanicion. Con polling plano no aporta nada: fuera.
            io.ConfigInputTrickleEventQueue = false;
            io.DisplaySize = ImVec2(g_DisplayWidth, g_DisplayHeight);

            LoadAllFonts(io.Fonts);
            if (theme::FontIndex == 12)
            {
                if (ImFont* selected = nativeFont(mc::gui::nativeTextShadow()))
                    io.FontDefault = selected;
            }
            else if (theme::FontIndex >= 0 && theme::FontIndex < 12 &&
                     theme::FontIndex < io.Fonts->Fonts.Size)
                io.FontDefault = io.Fonts->Fonts[theme::FontIndex];

            ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
            mc::localcape::install();

            g_Initialized = true;
            input::init();
            ModuleManager::get().notifyInfo("Azyre | 1.1.0 injected - INSERT to open", 6.0f);
            MC_LOG("[SUCCESS] ImGui initialized successfully!");
        }
        else
        {
            MC_LOG_ERROR("[ERROR] Failed to get D3D11 Device: 0x%08X", hr);
        }
    }

    if (g_Initialized && g_pd3dDeviceContext)
    {
        input::updateFrame();

        g_pd3dDeviceContext->OMGetRenderTargets(1, &g_originalRenderTargetView, &g_originalDepthStencilView);

        // There is no Win32 backend in this UWP build to advance ImGui's clock.
        static FrameMeter::Clock::time_point previousFrame{};
        const auto frameStart = FrameMeter::Clock::now();
        ImGui::GetIO().DeltaTime = FrameMeter::delta(previousFrame, frameStart);
        previousFrame = frameStart;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();

        // Diagnostico del pipeline de scroll: el evento encolado por
        // input::updateFrame debe verse aqui como io.MouseWheel != 0.
        if (ImGui::GetIO().MouseWheel != 0.0f)
        {
            static ULONGLONG lastMwDbg = 0;
            ULONGLONG nowMw = GetTickCount64();
            if (nowMw - lastMwDbg > 200ull)
            {
                lastMwDbg = nowMw;
                MC_LOG("[WheelDBG] io.MouseWheel=%.2f tras NewFrame",
                       ImGui::GetIO().MouseWheel);
            }
        }

        Game::get().update();
        mainmenu::observeLocalPlayer(Game::get().localFound());
        ecs::get().sync(Game::get());
        ecs::get().syncBlocks(Game::get());
        ecs::get().dispatcher.update();
        ModuleManager::get().handleKeybinds();

        static float tickAccum = 0.0f;
        tickAccum += ImGui::GetIO().DeltaTime;
        if (tickAccum >= 0.05f)
        {
            int steps = (int)(tickAccum / 0.05f);
            if (steps > 4)
                steps = 4;
            tickAccum -= steps * 0.05f;
            for (int i = 0; i < steps; ++i)
                ModuleManager::get().onTick();
        }

        ModuleManager::get().onFrame(ImGui::GetIO().DeltaTime);
        // Advance the shared local model-rotation helper every Present. Its
        // lifetime must not depend on Scaffold being enabled: KillAura and
        // other combat modules use the same render-scoped model hook.
        rotation_helper::updateClientRotation();

        // NOTA (rotaciones visuales): se probo escribir el par de render
        // (+0x44/+0x48) para girar solo el modelo — MUEVE LA CAMARA: en
        // este build camara y modelo comparten el render rot (no hay un
        // campo separado en +0x38..+0x7C). La unica aplicacion segura es
        // el hook del MovePlayerPacket (ChatHook::applyRotation) —
        // rotacion 100% server-side, igual que Solstice.

        // Los paneles acrilicos de los widgets registran sus rects este frame;
        // el BlurHelper los compone en el backbuffer (shader Glass) en runPass.
        mc::blur::beginAcrylic();
        ModuleManager::get().onRender();
        const bool startScreenBackground = startscreen::render();
        menu::handleInput();
        menu::render();
        menu::renderHudChrome();
        renderWelcomeAnimation();

        // ImGui mantiene un LOCK de wheeling (g.WheelingWindow): la ventana
        // que lo toma se queda con TODOS los eventos de wheel hasta que el
        // mouse se mueve de golpe o venza el timer (~16s). Si esa ventana
        // dejo de existir (cambio de estilo de GUI, drawer cerrado, child
        // reciclado), sigue "scrolleando en la nada" y se come el wheel de
        // TODA la GUI — marcaba WheelingWindowScrolledFrame cada frame y los
        // scrolls custom se saltaban solos. Soltar locks muertos: a estas
        // alturas del frame, toda ventana viva ya hizo Begin/End.
        if (GImGui && GImGui->WheelingWindow &&
            GImGui->WheelingWindow->LastFrameActive != ImGui::GetFrameCount())
        {
            GImGui->WheelingWindow = nullptr;
            GImGui->WheelingWindowStartFrame = -1;
            GImGui->WheelingWindowScrolledFrame = -1;
            GImGui->WheelingWindowReleaseTimer = 0.0f;
            GImGui->WheelingWindowWheelRemainder = ImVec2(0.0f, 0.0f);
        }

        ImGui::EndFrame();
        ImGui::Render();

        // Blur del frame del juego cuando algo lo usa. Con el menu abierto va
        // a full rate; en juego se limita a ~30Hz.
            mc::blur::setDisplaySize(g_DisplayWidth, g_DisplayHeight);

            // XAML screens still use the overlay RTV for backdrop capture.
            // Keep the game proxy and motion blur off during those transitions.
            const bool gameScreen = gameScreenOpen();
            blur::motion::Scene scene{};
            const auto& game = Game::get();
            if (blur::motionBlurEnabled() && game.localFound() && input::windowActive() &&
                !gameScreen && !menu::uiOwnsInput() && menu::animationAlpha() <= 0.001f &&
                !game.client().chatOpen())
            {
                const auto player = game.localPlayer();
                const auto pos = player.posExact();
                scene = {game.levelAddr(), game.localAddr(), game.client().perspective(),
                         pos.x, pos.y, pos.z, player.yaw(), player.pitch()};
            }
            const bool motionActive = blur::motion::prepare(scene);
            if (unlockFps())
            {
                const char* screen = menu::uiOwnsInput() ? "client" : gameScreen ? "game-ui" :
                                     Game::get().localFound() ? "world" : "menu";
                g_overlayTiming.begin(g_pd3dDevice, g_pd3dDeviceContext, screen,
                                      pacing::isExtraFrame(), pacing::optimizeHudBlur(),
                                      motionActive);
            }
            if (!gameScreen)
                mc::blur::identifyGameBbRTV(g_originalRenderTargetView);

            // El composite Mica debe correr a FULL RATE durante TODO el fade
            // (incluido el de cierre): con el menu visible() en false y solo
            // el throttle de 33ms, los frames alternan frost/sin-frost durante
            // la animacion de cierre = parpadeo.
            bool fadeActive = mc::menu::animationAlpha() > 0.001f;
            const bool bdWanted = mc::blur::wanted();
            mc::blur::setRecording(bdWanted);
            mc::blur::armProxy(bdWanted && !gameScreen);
            if (bdWanted)
            {
                static ULONGLONG lastPassMs = 0;
                ULONGLONG nowMs = GetTickCount64();
                // MotionBlur graba a full rate: los ghosts deben ser frames
                // consecutivos o el trail queda entrecortado.
                if (mc::menu::visible() || fadeActive || motionActive ||
                    mc::blur::hasAcrylic() || mc::blur::fullRateRequested() ||
                    nowMs - lastPassMs >= 33ull)
                {
                    const bool compatible = g_backBufferDesc.SampleDesc.Count == 1 &&
                        g_backBufferDesc.ArraySize == 1 && g_backBufferDesc.Width == g_DisplayWidth &&
                        g_backBufferDesc.Height == g_DisplayHeight;
                    mc::blur::runPass(g_originalRenderTargetView, !gameScreen,
                                      compatible ? g_mainRenderTargetView : nullptr);
                    lastPassMs = nowMs;
                }
            }
            else
            {
                mc::blur::clearRing();
            }

        g_overlayTiming.effectsDone(g_pd3dDeviceContext);

        // Con el proxy activo el juego nunca dibujo en el backbuffer real:
        // volcar el frame capturado antes de renderizar el overlay.
        if (void* proxyFrame = mc::blur::takeProxyFrame())
        {
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
            renderQuadToCurrentRT((ID3D11ShaderResourceView*)proxyFrame,
                                  (UINT)g_DisplayWidth, (UINT)g_DisplayHeight);
        }

        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);

        if (startScreenBackground)
            mc::blur::drawStartMenuBackground(g_mainRenderTargetView,
                                               static_cast<float>(ImGui::GetTime()));

        // Solstice blur (D2D): SOLO en modo Solstice. En modo Native, D2D queda
        // completamente inerte (ni init ni begin/end) para no interferir con el
        // device del juego. La init es lazy: la primera vez que se usa.
#ifdef _MSC_VER
        bool d2dActive = (mc::gui::blurMode() == 1);
        if (d2dActive)
        {
            static bool s_d2dInited = false;
            if (!s_d2dInited)
            {
                D2D::init(pSwapChain, g_pd3dDevice);
                s_d2dInited = true;
            }
            IDXGISurface* d2dSurface = nullptr;
            if (SUCCEEDED(pSwapChain->GetBuffer(0, __uuidof(IDXGISurface), (void**)&d2dSurface)) &&
                d2dSurface)
            {
                D2D::beginRender(d2dSurface, 96.0f);
                d2dSurface->Release();
            }
        }
#endif
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
#ifdef _MSC_VER
        if (d2dActive)
            D2D::endRender();
#endif
        g_overlayTiming.finish(g_pd3dDeviceContext, true);

        if (g_originalRenderTargetView)
        {
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_originalRenderTargetView, g_originalDepthStencilView);
            g_originalRenderTargetView->Release();
            g_originalRenderTargetView = nullptr;
        }
        if (g_originalDepthStencilView)
        {
            g_originalDepthStencilView->Release();
            g_originalDepthStencilView = nullptr;
        }
    }
}

// Guardia SEH del hook de Present: el hook corre DENTRO del path de
// composicion XAML del juego (Windows.UI.Xaml -> game -> Present), donde
// cualquier excepcion que escape cruza un boundary WinRT noexcept y mata el
// proceso con fail-fast SIN dejar log. Con la guardia, una falta = frame de
// overlay saltado + reporte [Guard][Present] con el stack del culpable;
// el juego sigue presentando (oPresent SIEMPRE se llama).
static int presentGuardFilter(EXCEPTION_POINTERS* ep)
{
    mc::log::reportGuard("Present", ep);
    return EXCEPTION_EXECUTE_HANDLER;
}

static int resizeGuardFilter(EXCEPTION_POINTERS* ep)
{
    mc::log::reportGuard("Resize", ep);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void renderOverlay(IDXGISwapChain* pSwapChain)
{
    __try
    {
        presentBody(pSwapChain);
        // Capture the fully composed game/overlay image via a rotating set of
        // staging textures. The encoder and file writes run on a worker.
        mc::replay::capturePresent(pSwapChain);
    }
    __except (presentGuardFilter(GetExceptionInformation()))
    {
        g_overlayTiming.finish(g_pd3dDeviceContext, false);
        // Dejar a ImGui en estado coherente: la falta pudo ocurrir entre
        // NewFrame y EndFrame y el proximo frame debe poder arrancar.
        __try
        {
            if (ImGui::GetCurrentContext() && GImGui && GImGui->WithinFrameScope)
            {
                ImGui::EndFrame();
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_overlayDead = true;
        }
    }
}

struct GameplayTiming
{
    unsigned count = 0;
    double frame = 0, peak = 0, overlay = 0;

    void add(double ms, double cpu)
    {
        ++count;
        frame += ms;
        peak = (std::max)(peak, ms);
        overlay += cpu;
    }

    void report(const char* group)
    {
        if (count)
            MC_LOG("[UnlockFPS] gameplay=%s n=%u mean=%.2fms peak=%.2fms overlay=%.2fms",
                   group, count, frame / count, peak, overlay / count);
        *this = {};
    }
};

template<class Present>
static HRESULT presentFrame(IDXGISwapChain* chain, UINT sync, UINT flags,
                            const char* api, Present original)
{
    // Some DXGI implementations forward one entry point to the other.
    if (g_inPresent || (flags & DXGI_PRESENT_TEST))
        return original(sync, flags);
    struct Guard
    {
        Guard() { g_inPresent = true; }
        ~Guard() { g_inPresent = false; }
    } guard;

    const bool changed = g_pSwapChain != chain;
    if (changed)
    {
        g_pSwapChain = chain;
        g_frames.reset();
    }
    const auto overlayStart = FrameMeter::Clock::now();
    static thread_local uint64_t readHits = 0, readMisses = 0;
    if (unlockFps())
    {
        mem::FrameReads reads;
        renderOverlay(chain);
        readHits += reads.hits;
        readMisses += reads.misses;
    }
    else
        renderOverlay(chain);

    const UINT inputSync = sync, inputFlags = flags;
    applyPresentPolicy(chain, sync, flags);
    const auto presentStart = FrameMeter::Clock::now();
    const HRESULT hr = original(sync, flags);
    const auto now = FrameMeter::Clock::now();
    const auto previous = g_frames.last;
    if (hr == S_OK)
    {
        ++g_presented;
        g_frames.sample(now);
    }
    else if (FAILED(hr) || hr == DXGI_STATUS_OCCLUDED)
        g_frames.reset();

    static thread_local bool wasEnabled = false;
    static thread_local HRESULT lastResult = S_OK;
    static thread_local auto nextReport = now;
    static thread_local double overlayMs = 0, presentMs = 0;
    static thread_local unsigned count = 0, extra = 0;
    static thread_local GameplayTiming clicks, other, extraClicks, extraOther;
    const bool enabled = unlockFps();
    if (enabled && hr == S_OK)
    {
        using Ms = std::chrono::duration<double, std::milli>;
        const double cpu = Ms(presentStart - overlayStart).count();
        overlayMs += cpu;
        const auto& keys = input::frameKeys();
        if (keys.gameplay && previous != FrameMeter::Clock::time_point{} &&
            now - previous < std::chrono::seconds(1))
        {
            auto& group = pacing::isExtraFrame() ? (keys.mousePress ? extraClicks : extraOther)
                                                : (keys.mousePress ? clicks : other);
            group.add(Ms(now - previous).count(), cpu);
        }
        presentMs += Ms(now - presentStart).count();
        ++count;
        extra += mc::pacing::isExtraFrame() ? 1u : 0u;
    }
    if (changed || enabled != wasEnabled || (hr != lastResult && FAILED(hr)) ||
        (enabled && now >= nextReport))
    {
        MC_LOG("[UnlockFPS] %s active=%d sync=%u->%u flags=0x%X->0x%X hr=0x%08X fps=%.1f",
               api, enabled, inputSync, sync, inputFlags, flags, (unsigned)hr, g_frames.fps);
        if (count > 1)
            MC_LOG("[UnlockFPS] samples=%u extra=%u overlay=%.2fms present=%.2fms pageHits/frame=%llu checks/frame=%llu",
                   count, extra, overlayMs / count, presentMs / count, readHits / count, readMisses / count);
        readHits = readMisses = 0;
        clicks.report("click");
        other.report("other");
        extraClicks.report("extra-click");
        extraOther.report("extra-other");
        count = extra = 0;
        overlayMs = presentMs = 0;
        wasEnabled = enabled;
        lastResult = hr;
        nextReport = now + std::chrono::seconds(10);
    }
    return hr;
}

static HRESULT __stdcall HookedPresent(IDXGISwapChain* chain, UINT sync, UINT flags)
{
    return presentFrame(chain, sync, flags, "Present",
                        [=](UINT s, UINT f) { return oPresent(chain, s, f); });
}

static HRESULT __stdcall HookedPresent1(IDXGISwapChain1* chain, UINT sync, UINT flags,
                                        const DXGI_PRESENT_PARAMETERS* parameters)
{
    return presentFrame(chain, sync, flags, "Present1",
                        [=](UINT s, UINT f) { return oPresent1(chain, s, f, parameters); });
}

static HRESULT __stdcall HookedResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height,
                                             DXGI_FORMAT NewFormat, UINT SwapChainFlags)
{
    __try
    {
        MC_LOG("[VTable] ResizeBuffers called - Width: %d, Height: %d", Width, Height);

        mc::replay::releaseVideoResources();

        mc::arraybloom::release();
        mc::blur::onResize();

        if (g_pd3dDeviceContext)
        {
            g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
        }

        if (g_mainRenderTargetView)
        {
            g_mainRenderTargetView->Release();
            g_mainRenderTargetView = nullptr;
        }
    }
    __except (resizeGuardFilter(GetExceptionInformation()))
    {
    }

    HRESULT hr = oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);

    __try
    {
        if (g_Initialized && SUCCEEDED(hr))
        {
            g_frames.reset();
            CreateRenderTarget(pSwapChain);

            if (g_pd3dDeviceContext)
            {
                g_DisplayWidth = (float)Width;
                g_DisplayHeight = (float)Height;
                ImGui::GetIO().DisplaySize = ImVec2(g_DisplayWidth, g_DisplayHeight);
            }
        }
    }
    __except (resizeGuardFilter(GetExceptionInformation()))
    {
    }

    return hr;
}

bool install()
{
    MC_LOG("[VTable] ========================================");
    MC_LOG("[VTable] Installing VTable hooks");
    MC_LOG("[VTable] ========================================");

    IDXGISwapChain* pDummySwapChain = nullptr;
    ID3D11Device* pDummyDevice = nullptr;
    ID3D11DeviceContext* pDummyContext = nullptr;

    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 1;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferDesc.Width = 1;
    desc.BufferDesc.Height = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = GetDesktopWindow();
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Windowed = TRUE;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        0,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &desc,
        &pDummySwapChain,
        &pDummyDevice,
        nullptr,
        &pDummyContext);

    if (FAILED(hr) || !pDummySwapChain)
    {
        MC_LOG_ERROR("[ERROR] Failed to create dummy swapchain: 0x%08X", hr);
        return false;
    }

    void** pVTable = *(void***)pDummySwapChain;
    oPresent = (PresentFunc)pVTable[8];
    IDXGISwapChain1* chain1 = nullptr;
    if (SUCCEEDED(pDummySwapChain->QueryInterface(IID_PPV_ARGS(&chain1))))
    {
        g_present1VTable = *reinterpret_cast<void***>(chain1);
        oPresent1 = reinterpret_cast<Present1Func>(g_present1VTable[kPresent1Slot]);
    }
    oResizeBuffers = (ResizeBuffersFunc)pVTable[13];

    MC_LOG("[VTable] Original Present at: 0x%p", oPresent);
    MC_LOG("[VTable] Original Present1 at: 0x%p", oPresent1);
    MC_LOG("[VTable] Original ResizeBuffers at: 0x%p", oResizeBuffers);

    g_pSwapChainVTable = pVTable;

    DWORD oldProtect;
    VirtualProtect(&pVTable[8], sizeof(void*), PAGE_READWRITE, &oldProtect);
    pVTable[8] = (void*)HookedPresent;
    VirtualProtect(&pVTable[8], sizeof(void*), oldProtect, &oldProtect);

    VirtualProtect(&pVTable[13], sizeof(void*), PAGE_READWRITE, &oldProtect);
    pVTable[13] = (void*)HookedResizeBuffers;
    VirtualProtect(&pVTable[13], sizeof(void*), oldProtect, &oldProtect);

    if (chain1)
    {
        auto slot = &g_present1VTable[kPresent1Slot];
        if (oPresent1 && VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect))
        {
            *slot = reinterpret_cast<void*>(HookedPresent1);
            VirtualProtect(slot, sizeof(void*), oldProtect, &oldProtect);
        }
        else
        {
            g_present1VTable = nullptr;
            MC_LOG_ERROR("[DX11] Cannot install Present1");
        }
        chain1->Release();
    }

    pDummySwapChain->Release();
    pDummyDevice->Release();
    pDummyContext->Release();

    mc::pacing::install();
    MC_LOG("[SUCCESS] VTable hooks installed successfully!");
    return true;
}

void shutdown()
{
    setUnlockFps(false);
    mc::pacing::uninstall();
    g_overlayTiming.release();
    mc::localcape::uninstall();

    // Texturas propias antes de soltar el device (sprites de efectos, etc).
    if (g_startupGlowSrv)
    {
        g_startupGlowSrv->Release();
        g_startupGlowSrv = nullptr;
    }
    g_startupGlowAttempted = false;
    mc::fxsprites::unloadAll();
    mc::resources::unloadAll();
    mc::itemicons::unloadAll();
#ifdef _MSC_VER
    D2D::shutdown();
#endif

    mc::arraybloom::release();
    mc::blur::shutdown();

    if (g_pSwapChainVTable)
    {
        MC_LOG("[VTable] Restoring original VTable...");
        DWORD oldProtect;
        VirtualProtect(&g_pSwapChainVTable[8], sizeof(void*), PAGE_READWRITE, &oldProtect);
        g_pSwapChainVTable[8] = (void*)oPresent;
        VirtualProtect(&g_pSwapChainVTable[8], sizeof(void*), oldProtect, &oldProtect);

        VirtualProtect(&g_pSwapChainVTable[13], sizeof(void*), PAGE_READWRITE, &oldProtect);
        g_pSwapChainVTable[13] = (void*)oResizeBuffers;
        VirtualProtect(&g_pSwapChainVTable[13], sizeof(void*), oldProtect, &oldProtect);
        if (g_present1VTable)
        {
            auto slot = &g_present1VTable[kPresent1Slot];
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect))
            {
                *slot = reinterpret_cast<void*>(oPresent1);
                VirtualProtect(slot, sizeof(void*), oldProtect, &oldProtect);
            }
            g_present1VTable = nullptr;
        }
        g_pSwapChainVTable = nullptr;
    }


    if (g_Initialized)
    {
        MC_LOG("[DX11] Shutting down ImGui");
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext();
        g_Initialized = false;
    }

    if (g_mainRenderTargetView)
    {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
    if (g_pd3dDeviceContext)
    {
        g_pd3dDeviceContext->Release();
        g_pd3dDeviceContext = nullptr;
    }
    if (g_pd3dDevice)
    {
        g_pd3dDevice->Release();
        g_pd3dDevice = nullptr;
    }
    if (g_pSwapChain)
    {
        g_pSwapChain = nullptr;
    }
}

}
