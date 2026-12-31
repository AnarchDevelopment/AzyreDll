#include "ArrayBloom.hpp"
#include "DX11.hpp"
#include "Framework/Log.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace mc::arraybloom {
namespace {
using Microsoft::WRL::ComPtr;

struct Surface
{
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> texture;

    bool create(ID3D11Device* device, UINT width, UINT height)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> image;
        return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &image)) &&
               SUCCEEDED(device->CreateRenderTargetView(image.Get(), nullptr, &target)) &&
               SUCCEEDED(device->CreateShaderResourceView(image.Get(), nullptr, &texture));
    }
};

struct Resources
{
    Surface mask, horizontal;
    ComPtr<ID3D11PixelShader> blurX, blurY, savedShader;
    ComPtr<ID3D11RenderTargetView> savedTarget;
    ComPtr<ID3D11DepthStencilView> savedDepth;
    ComPtr<ID3D11ShaderResourceView> savedSlot1;
    UINT width = 0, height = 0;
    bool failed = false;
} gpu;

// ImGui blends into a transparent target, so the mask stores premultiplied
// RGB. Convert back to straight alpha before each standard ImGui blend.
constexpr char shader[] = R"(
Texture2D image : register(t0);
Texture2D mask : register(t1);
SamplerState linearSampler : register(s0);
float4 main(float4 pos:SV_POSITION, float4 tint:COLOR0, float2 uv:TEXCOORD0):SV_Target
{
    uint w, h;
    image.GetDimensions(w,h);
    float2 stepUV = AXIS / float2(w,h);
    float4 sum = image.Sample(linearSampler,uv);
    float weight = 1.0;
    [unroll] for (int i=1; i<=12; i+=2)
    {
        float a = exp(-i*i/32.0);
        float b = exp(-(i+1)*(i+1)/32.0);
        float2 offset = stepUV * (i + b/(a+b));
        sum += (a+b)*(image.Sample(linearSampler,uv+offset)+image.Sample(linearSampler,uv-offset));
        weight += 2.0*(a+b);
    }
    // Composite the halo only outside the original mask. The regular
    // pass owns the entire fill opacity, even with backdrop blur off.
    float alpha = sum.a / weight;
    if (AXIS.y > 0.0)
        alpha *= 1.0 - mask.Sample(linearSampler,uv).a;
    return float4(sum.rgb / max(sum.a,0.0001), alpha) * tint;
}
)";

bool compile(ID3D11Device* device, const char* axis, ID3D11PixelShader** output)
{
    D3D_SHADER_MACRO defines[] = {{"AXIS", axis}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, defines, nullptr, "main", "ps_4_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
    {
        MC_LOG_ERROR("[ArrayList] %s", errors ? (const char*)errors->GetBufferPointer() : "Bloom compile failed");
        return false;
    }
    return SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, output));
}

bool prepare(ID3D11Device* device, UINT width, UINT height)
{
    if (!gpu.blurX && !compile(device, "float2(1,0)", &gpu.blurX)) return false;
    if (!gpu.blurY && !compile(device, "float2(0,1)", &gpu.blurY)) return false;
    if (width <= gpu.width && height <= gpu.height) return true;
    gpu.width = (std::max)(gpu.width, (width + 63u) & ~63u);
    gpu.height = (std::max)(gpu.height, (height + 63u) & ~63u);
    return gpu.mask.create(device, gpu.width, gpu.height) &&
           gpu.horizontal.create(device, gpu.width, gpu.height);
}

void bindEmpty(ID3D11DeviceContext* ctx, Surface& surface)
{
    constexpr float clear[4]{};
    ctx->OMSetRenderTargets(1, surface.target.GetAddressOf(), nullptr);
    ctx->ClearRenderTargetView(surface.target.Get(), clear);
}

void startMask(const ImDrawList*, const ImDrawCmd*)
{
    auto* ctx = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
    ctx->OMGetRenderTargets(1, &gpu.savedTarget, &gpu.savedDepth);
    ctx->PSGetShader(&gpu.savedShader, nullptr, nullptr);
    bindEmpty(ctx, gpu.mask);
}

void horizontalPass(const ImDrawList*, const ImDrawCmd*)
{
    auto* ctx = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
    bindEmpty(ctx, gpu.horizontal);
    ctx->PSSetShader(gpu.blurX.Get(), nullptr, 0);
}

void verticalPass(const ImDrawList*, const ImDrawCmd*)
{
    auto* ctx = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
    ctx->OMSetRenderTargets(1, gpu.savedTarget.GetAddressOf(), gpu.savedDepth.Get());
    gpu.savedTarget.Reset();
    gpu.savedDepth.Reset();
    ctx->PSGetShaderResources(1, 1, &gpu.savedSlot1);
    ctx->PSSetShaderResources(1, 1, gpu.mask.texture.GetAddressOf());
    ctx->PSSetShader(gpu.blurY.Get(), nullptr, 0);
}

void restore(const ImDrawList*, const ImDrawCmd*)
{
    auto* ctx = static_cast<ID3D11DeviceContext*>(dx11::d3dContext());
    ctx->PSSetShaderResources(1, 1, gpu.savedSlot1.GetAddressOf());
    gpu.savedSlot1.Reset();
    ctx->PSSetShader(gpu.savedShader.Get(), nullptr, 0);
    gpu.savedShader.Reset();
}
}

bool begin(ImDrawList* draw, int width, int height)
{
    auto* device = static_cast<ID3D11Device*>(dx11::d3dDevice());
    if (!device || !dx11::d3dContext() || gpu.failed || width <= 0 || height <= 0)
        return false;
    if (!prepare(device, width, height))
    {
        gpu.failed = true;
        MC_LOG_ERROR("[ArrayList] Bloom unavailable");
        return false;
    }
    draw->PushClipRect({0,0}, {float(width),float(height)}, false);
    draw->AddCallback(startMask, nullptr);
    return true;
}

void end(ImDrawList* draw, ImVec2 origin, int width, int height, float opacity)
{
    const ImVec2 uv(float(width)/gpu.width, float(height)/gpu.height);
    draw->AddCallback(horizontalPass, nullptr);
    draw->AddImage(ImTextureRef((void*)gpu.mask.texture.Get()), {0,0}, {float(width),float(height)}, {0,0}, uv);
    draw->PopClipRect();
    draw->AddCallback(verticalPass, nullptr);
    draw->AddImage(ImTextureRef((void*)gpu.horizontal.texture.Get()), origin,
                   {origin.x+width, origin.y+height}, {0,0}, uv, IM_COL32(255,255,255,int(255*opacity)));
    draw->AddCallback(restore, nullptr);
}

void release() { gpu = {}; }
}
