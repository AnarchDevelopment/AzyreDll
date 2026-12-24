#include "SDK/World/LocalCape.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Render/DX11.hpp"
#include "Render/ResourceSprites.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Entity/Actor.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "resource.h"

#include <atomic>
#include <d3d11.h>
#include <string>

namespace mc::localcape {
namespace {

using CapeRenderFn = void(__fastcall*)(void* renderer, void* actor,
    float partialTick);
using ModelPartRenderFn = unsigned __int64(__fastcall*)(void* modelPart,
    void* renderContext, float scale);
using GameStringAssignFn = void*(__fastcall*)(void* destination,
    const char* source, size_t length);
using SetShaderResourcesFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,
    UINT startSlot, UINT numViews, ID3D11ShaderResourceView* const* views);

CapeRenderFn g_originalCapeRender = nullptr;
ModelPartRenderFn g_originalModelPartRender = nullptr;
SetShaderResourcesFn g_originalSetShaderResources = nullptr;
void* g_capeRenderTarget = nullptr;
void* g_modelPartRenderTarget = nullptr;
bool g_installed = false;
thread_local unsigned g_nativeCapeRenderDepth = 0;
thread_local void* g_nativeCapeActor = nullptr;
std::atomic<bool> g_loggedCapeOverride{false};
std::atomic<bool> g_loggedCapeTexture{false};

bool isLocalActor(void* actor)
{
    if (!actor)
        return false;

    const uintptr_t address = reinterpret_cast<uintptr_t>(actor);
    const uintptr_t localAddress = Game::get().localAddr();
    if (address == localAddress)
        return true;

    const Actor rendered(address);
    const Actor local(localAddress);
    if (!rendered.valid() || !local.valid())
        return false;
    if (rendered.isLocal())
        return true;

    const uint64_t renderedId = rendered.runtimeId();
    return renderedId != 0 && renderedId == local.runtimeId();
}

uintptr_t skinInfo(void* actor)
{
    const uintptr_t address = reinterpret_cast<uintptr_t>(actor);
    if (!address || !mem::isReadable(address + off::player::SkinInfo,
            sizeof(uintptr_t)))
        return 0;
    const uintptr_t info = mem::read<uintptr_t>(address + off::player::SkinInfo);
    return info && mem::isReadable(info + off::skin::CapeId, 0x20) ? info : 0;
}

uintptr_t featureModel(void* actor)
{
    const uintptr_t info = skinInfo(actor);
    const uintptr_t field = info ? info + off::skin::FeatureModel : 0;
    if (!field || !mem::isReadable(field, sizeof(uintptr_t)))
        return 0;
    return mem::read<uintptr_t>(field);
}

unsigned __int64 __fastcall modelPartRenderDetour(void* modelPart,
    void* renderContext, float scale)
{
    const auto original = g_originalModelPartRender;
    if (!original)
        return 0;

    bool isCapePart = false;
    if (g_nativeCapeRenderDepth != 0 && g_nativeCapeActor && modelPart)
    {
        const uintptr_t model = featureModel(g_nativeCapeActor);
        isCapePart = model && reinterpret_cast<uintptr_t>(modelPart) ==
            model + off::model::PlayerCapePart;
    }

    ID3D11ShaderResourceView* previousSrv = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11ShaderResourceView* capeSrv = nullptr;
    if (isCapePart)
    {
        context = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
        capeSrv = static_cast<ID3D11ShaderResourceView*>(
            resources::srv(IDR_CAPE));
        if (context && capeSrv && g_originalSetShaderResources)
        {
            context->PSGetShaderResources(0, 1, &previousSrv);
            // The renderer binds the cape material before ModelPart::render.
            // Replacing PSSetShaderResources only while inside this call misses
            // that earlier bind, so override the active slot immediately before
            // the cape mesh is submitted.
            g_originalSetShaderResources(context, 0, 1, &capeSrv);
            if (!g_loggedCapeTexture.exchange(true))
                MC_LOG("[Cape] custom texture bound immediately before cape mesh");
        }
    }
    const unsigned __int64 result = original(modelPart, renderContext, scale);
    if (isCapePart)
    {
        if (context && capeSrv && g_originalSetShaderResources)
            g_originalSetShaderResources(context, 0, 1, &previousSrv);
        if (previousSrv)
            previousSrv->Release();
    }
    return result;
}

void __fastcall capeRenderDetour(void* renderer, void* actor,
    float partialTick)
{
    const auto original = g_originalCapeRender;
    if (!original)
        return;

    if (!isLocalActor(actor))
    {
        original(renderer, actor, partialTick);
        return;
    }

    const uintptr_t info = skinInfo(actor);
    const uintptr_t capeId = info ? info + off::skin::CapeId : 0;
    const uintptr_t assignAddress = mem::resolve(off::fn::GameStringAssign);
    if (!capeId || !assignAddress || !mem::isReadable(capeId, 0x20))
    {
        original(renderer, actor, partialTick);
        return;
    }

    const std::string previousCapeId = mem::readString(capeId);
    constexpr char kMineconCapeId[] = "MineconSteveCape2011";
    const auto assign = reinterpret_cast<GameStringAssignFn>(assignAddress);
    assign(reinterpret_cast<void*>(capeId), kMineconCapeId,
        sizeof(kMineconCapeId) - 1);

    void* previousActor = g_nativeCapeActor;
    g_nativeCapeActor = actor;
    ++g_nativeCapeRenderDepth;
    original(renderer, actor, partialTick);
    --g_nativeCapeRenderDepth;
    g_nativeCapeActor = previousActor;

    assign(reinterpret_cast<void*>(capeId), previousCapeId.data(),
        previousCapeId.size());

    if (!g_loggedCapeOverride.exchange(true))
        MC_LOG("[Cape] native Minecon cape path enabled for local player");
}

bool installHook(uintptr_t rva, void* detour, void** original, void*& target,
    const char* label)
{
    if (target)
        return true;
    const uintptr_t address = mem::resolve(rva);
    if (!address || !mem::isReadable(address, 16) ||
        !hook::create(reinterpret_cast<void*>(address), detour, original))
    {
        MC_LOG_ERROR("[Cape] failed to install %s hook", label);
        target = nullptr;
        return false;
    }
    target = reinterpret_cast<void*>(address);
    return true;
}

}

bool install()
{
    if (g_installed)
        return true;

    auto* context = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
    if (!context)
        return false;

    void** vtable = *reinterpret_cast<void***>(context);
    if (!vtable || !mem::isReadable(reinterpret_cast<uintptr_t>(vtable),
            9 * sizeof(void*)))
    {
        MC_LOG_ERROR("[Cape] D3D11 context vtable is unavailable");
        return false;
    }

    g_originalSetShaderResources = reinterpret_cast<SetShaderResourcesFn>(
        vtable[8]);

    const bool modelPart = installHook(off::fn::ModelPartRender,
        reinterpret_cast<void*>(&modelPartRenderDetour),
        reinterpret_cast<void**>(&g_originalModelPartRender),
        g_modelPartRenderTarget, "model-part render");
    const bool nativeCape = modelPart && installHook(off::fn::PlayerCapeRender,
        reinterpret_cast<void*>(&capeRenderDetour),
        reinterpret_cast<void**>(&g_originalCapeRender),
        g_capeRenderTarget, "native cape render");
    if (!modelPart || !nativeCape)
    {
        uninstall();
        return false;
    }

    g_installed = true;
    MC_LOG("[Cape] native Minecon cape renderer installed");
    return true;
}

void uninstall()
{
    if (g_capeRenderTarget)
    {
        hook::remove(g_capeRenderTarget);
        g_capeRenderTarget = nullptr;
        g_originalCapeRender = nullptr;
    }
    if (g_modelPartRenderTarget)
    {
        hook::remove(g_modelPartRenderTarget);
        g_modelPartRenderTarget = nullptr;
        g_originalModelPartRender = nullptr;
    }
    g_originalSetShaderResources = nullptr;
    g_nativeCapeRenderDepth = 0;
    g_nativeCapeActor = nullptr;
    g_installed = false;
}

}
