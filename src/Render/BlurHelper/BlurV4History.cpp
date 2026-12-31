#include "BlurV4History.hpp"
#include "BlurDetail.hpp"

#include <algorithm>
#include <cmath>

namespace mc::blur::v4 {
namespace {
ID3D11Texture2D* history = nullptr;
ID3D11ShaderResourceView* historyView = nullptr;
D3D11_TEXTURE2D_DESC historyDesc{};
DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;
unsigned int used = 0;
unsigned int next = 0;
Clock::time_point stamps[8]{};
Clock::time_point nextCapture{};
float windowSeconds = 0.f;
}

void reset()
{
    nextCapture = {};
    used = 0;
    next = 0;
}

void release()
{
    if (historyView) { historyView->Release(); historyView = nullptr; }
    if (history) { history->Release(); history = nullptr; }
    historyDesc = {};
    viewFormat = DXGI_FORMAT_UNKNOWN;
    reset();
}

bool capture(ID3D11ShaderResourceView* source, unsigned int frames, Clock::time_point now)
{
    if (!source || !detail::g_device || !detail::g_context)
        return false;
    // Frames describes a 60 Hz exposure window, including the current image.
    // Spread at most eight raw samples across it even on high-refresh displays.
    frames = std::clamp(frames, 2u, 30u);
    windowSeconds = float(frames) / 60.f;
    const auto slots = std::min(frames - 1, 8u);
    const auto interval = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<float>(float(frames - 1) / (60.f * slots)));
    frames = slots;
    if (used && now < nextCapture)
        return true;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    source->GetDesc(&srvDesc);
    if (srvDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
        srvDesc.Texture2D.MostDetailedMip != 0)
        return false;

    ID3D11Resource* resource = nullptr;
    ID3D11Texture2D* texture = nullptr;
    source->GetResource(&resource);
    if (!resource)
        return false;
    const HRESULT query = resource->QueryInterface(__uuidof(ID3D11Texture2D),
                                                    reinterpret_cast<void**>(&texture));
    resource->Release();
    if (FAILED(query) || !texture)
        return false;

    D3D11_TEXTURE2D_DESC srcDesc{};
    texture->GetDesc(&srcDesc);
    if (srcDesc.SampleDesc.Count != 1)
    {
        texture->Release();
        return false;
    }

    if (!history || historyDesc.Width != srcDesc.Width ||
        historyDesc.Height != srcDesc.Height || historyDesc.Format != srcDesc.Format ||
        historyDesc.ArraySize != frames || viewFormat != srvDesc.Format)
    {
        release();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = srcDesc.Width;
        desc.Height = srcDesc.Height;
        desc.MipLevels = 1;
        desc.ArraySize = frames;
        desc.Format = srcDesc.Format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(detail::g_device->CreateTexture2D(&desc, nullptr, &history)))
        {
            texture->Release();
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format = srvDesc.Format;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        viewDesc.Texture2DArray.MostDetailedMip = 0;
        viewDesc.Texture2DArray.MipLevels = 1;
        viewDesc.Texture2DArray.FirstArraySlice = 0;
        viewDesc.Texture2DArray.ArraySize = frames;
        if (FAILED(detail::g_device->CreateShaderResourceView(history, &viewDesc, &historyView)))
        {
            release();
            texture->Release();
            return false;
        }
        historyDesc = desc;
        viewFormat = srvDesc.Format;
    }

    // Each slice holds an unprocessed frame. The composite never feeds back
    // into the history, preserving the ordered overlay behavior.
    detail::g_context->CopySubresourceRegion(history, D3D11CalcSubresource(0, next, 1),
                                             0, 0, 0, texture, 0, nullptr);
    texture->Release();
    stamps[next] = now;
    if (!used || now - nextCapture >= interval)
        nextCapture = now;
    nextCapture += interval;
    next = (next + 1) % frames;
    used = std::min(used + 1, frames);
    return true;
}

ID3D11ShaderResourceView* view() { return historyView; }
Samples samples(Clock::time_point now)
{
    Samples result{};
    for (unsigned i = 0; i < used; ++i)
    {
        const float age = std::chrono::duration<float>(now - stamps[i]).count();
        const float remaining = std::clamp(1.f - age / windowSeconds, 0.f, 1.f);
        result.weights[i] = remaining * std::exp2(-age * 20.f);
        if (result.weights[i] > 0.f)
            result.count = i + 1;
    }
    return result;
}
}
