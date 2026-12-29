// Standalone offscreen DX11 comparison. Link BlurShaders.cpp, BlurPasses.cpp,
// d3d11.lib and d3dcompiler.lib with /I src /DNOMINMAX.
#include "Render/BlurHelper/BlurShaders.hpp"
#include "Render/BlurHelper/BlurPasses.hpp"
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <vector>
#include <cstring>

namespace mc::blur::detail {
ID3D11Device* g_device{};
ID3D11DeviceContext* g_context{};
}
void mc::log::write(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    puts("");
}

using namespace mc::blur;
using namespace mc::blur::detail;
using Microsoft::WRL::ComPtr;

static void check(HRESULT hr)
{
    if (FAILED(hr))
    {
        printf("D3D failure 0x%08X\n", unsigned(hr));
        std::exit(1);
    }
}

struct Target
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    Target(UINT width, UINT height, bool fill = false)
    {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        std::vector<unsigned> pixels;
        if (fill)
        {
            pixels.resize(width * height);
            for (UINT y = 0; y < height; ++y)
                for (UINT x = 0; x < width; ++x)
                    pixels[y * width + x] = 0xff000000 | ((x/16 ^ y/16) * 0x3571u);
        }
        D3D11_SUBRESOURCE_DATA data{pixels.data(), width * 4, 0};
        check(g_device->CreateTexture2D(&d, fill ? &data : nullptr, &texture));
        check(g_device->CreateShaderResourceView(texture.Get(), nullptr, &view));
        check(g_device->CreateRenderTargetView(texture.Get(), nullptr, &target));
    }
};

static std::vector<unsigned> readPixels(Target& frame)
{
    D3D11_TEXTURE2D_DESC d{};
    frame.texture->GetDesc(&d);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(g_device->CreateTexture2D(&d, nullptr, &staging));
    g_context->OMSetRenderTargets(0, nullptr, nullptr);
    g_context->CopyResource(staging.Get(), frame.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    check(g_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m));
    std::vector<unsigned> pixels(d.Width*d.Height);
    for (UINT y = 0; y < d.Height; ++y)
        std::memcpy(pixels.data()+y*d.Width, static_cast<BYTE*>(m.pData)+y*m.RowPitch, d.Width*4);
    g_context->Unmap(staging.Get(), 0);
    return pixels;
}

int main(int argc, char** argv)
{
    const bool motion = argc > 1 && std::strcmp(argv[1], "--motion") == 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &device, nullptr, &ctx));
    g_device = device.Get();
    g_context = ctx.Get();
    if (!shaders::ensure()) return 1;
    constexpr UINT w = 1920, h = 980;
    Target src(w,h,true), a(w,h), b(w,h), half(w/2,h/2), q(w/4,h/4), out(w/4,h/4);
    Target prev(w,h);
    const float color[] = {0.25f, 0.5f, 0.75f, 1.f};
    ctx->ClearRenderTargetView(prev.target.Get(), color);
    for (int mode : {0, 2})
    {
        passes::motionBlur(src.view.Get(),prev.view.Get(),a.target.Get(),w,h,0.4f,mode);
        passes::copy(a.view.Get(),b.target.Get(),w,h);
        const auto reference = readPixels(b);
        ctx->ClearRenderTargetView(a.target.Get(), color);
        ctx->ClearRenderTargetView(b.target.Get(), color);
        passes::motionBlur(src.view.Get(),prev.view.Get(),a.target.Get(),w,h,0.4f,mode,
                           nullptr,0,0,b.target.Get());
        if (reference[0] == reference[32] || readPixels(a) != reference || readPixels(b) != reference)
            return 3;
        printf("MotionBlur mode %d: both outputs match all %u pixels\n", mode, w*h);
    }
    ComPtr<ID3D11Query> done;
    D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    check(device->CreateQuery(&qd, &done));
    using Clock = std::chrono::steady_clock;
    double times[2]{};
    constexpr int batch = 10, rounds = 6;
    for (int iteration = 0; iteration <= rounds; ++iteration)
    {
        for (int i = 0; i < 2; ++i)
        {
            const int optimized = (iteration + i) % 2;
            const auto start = Clock::now();
            for (int j = 0; j < batch; ++j)
            {
                if (motion)
                {
                    passes::motionBlur(src.view.Get(), prev.view.Get(), a.target.Get(),
                                       w, h, 0.4f, 0, nullptr, 0, 0, optimized ? b.target.Get() : nullptr);
                    if (!optimized)
                        passes::copy(a.view.Get(), b.target.Get(), w, h);
                }
                else if (optimized)
                {
                    passes::copy(src.view.Get(),half.target.Get(),w/2,h/2);
                    passes::riseGauss(half.view.Get(),q.target.Get(),w/4,h/4,1,0,9,1);
                    passes::riseGauss(q.view.Get(),out.target.Get(),w/4,h/4,0,1,9,1);
                }
                else
                {
                    passes::riseGauss(src.view.Get(),a.target.Get(),w,h,1,0,12,3);
                    passes::riseGauss(a.view.Get(),b.target.Get(),w,h,0,1,12,3);
                }
            }
            // Fence the whole batch in the standalone benchmark only.
            ctx->End(done.Get());
            ctx->Flush();
            HRESULT hr;
            while ((hr = ctx->GetData(done.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE)
            {
                if (Clock::now() - start > std::chrono::seconds(3)) return 2;
                SwitchToThread();
            }
            check(hr);
            if (iteration)
                times[optimized] += std::chrono::duration<double,std::milli>(Clock::now() - start).count();
        }
    }
    constexpr unsigned measured = rounds * batch;
    ctx->ClearState();
    shaders::release();
    printf("%s, %u samples, original %.3f ms, optimized %.3f ms\n",
           motion ? "MotionBlur" : "Rise", measured, times[0]/measured, times[1]/measured);
}
