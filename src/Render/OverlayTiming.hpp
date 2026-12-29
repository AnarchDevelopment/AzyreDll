#pragma once

#include "Framework/Log.hpp"

#include <chrono>
#include <d3d11.h>

namespace mc::dx11 {

// Sample the GPU separately from time blocked in Present. Keep at most one
// sample in flight and only collect it on a later frame without flushing.
class OverlayTiming
{
    using Clock = std::chrono::steady_clock;
    ID3D11Query* range_ = nullptr;
    ID3D11Query* stamps_[3]{};
    Clock::time_point next_{};
    bool pending_ = false;
    bool active_ = false;
    bool unavailable_ = false;
    const char* screen_ = "";
    bool extra_ = false;
    bool optimized_ = false;
    bool motion_ = false;

    bool create(ID3D11Device* device)
    {
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(device->CreateQuery(&desc, &range_)))
            return false;
        desc.Query = D3D11_QUERY_TIMESTAMP;
        for (auto& stamp : stamps_)
            if (FAILED(device->CreateQuery(&desc, &stamp)))
                return false;
        return true;
    }

    void collect(ID3D11DeviceContext* ctx)
    {
        constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT range{};
        const auto hr = ctx->GetData(range_, &range, sizeof(range), flags);
        if (hr == S_FALSE)
            return;
        pending_ = false;
        if (hr != S_OK || range.Disjoint || !range.Frequency)
            return;
        UINT64 t[3]{};
        for (int i = 0; i < 3; ++i)
            if (ctx->GetData(stamps_[i], &t[i], sizeof(t[i]), flags) != S_OK)
                return;
        if (t[0] <= t[1] && t[1] <= t[2])
            MC_LOG("[UnlockFPS] GPU screen=%s extra=%d optimize=%d motion=%d effects=%.3fms draw=%.3fms",
                   screen_, extra_, optimized_, motion_, (t[1] - t[0]) * 1000.0 / range.Frequency,
                   (t[2] - t[1]) * 1000.0 / range.Frequency);
    }

public:
    void release()
    {
        if (range_)
            range_->Release();
        for (auto* stamp : stamps_)
            if (stamp)
                stamp->Release();
        *this = {};
    }

    void begin(ID3D11Device* device, ID3D11DeviceContext* ctx, const char* screen,
               bool extra, bool optimized, bool motion)
    {
        if (pending_)
            collect(ctx);
        const auto now = Clock::now();
        if (unavailable_ || pending_ || active_ || now < next_)
            return;
        if (!range_ && !create(device))
        {
            release();
            unavailable_ = true;
            return;
        }
        next_ = now + std::chrono::milliseconds(1000);
        screen_ = screen;
        extra_ = extra;
        optimized_ = optimized;
        motion_ = motion;
        ctx->Begin(range_);
        ctx->End(stamps_[0]);
        active_ = true;
    }

    void effectsDone(ID3D11DeviceContext* ctx)
    {
        if (active_)
            ctx->End(stamps_[1]);
    }

    void finish(ID3D11DeviceContext* ctx, bool complete)
    {
        if (!active_)
            return;
        ctx->End(stamps_[2]);
        ctx->End(range_);
        active_ = false;
        pending_ = complete;
    }
};

}
