#pragma once

#include <d3d11.h>
#include <chrono>

namespace mc::blur::v4 {
using Clock = std::chrono::steady_clock;
struct Samples
{
    unsigned count{};
    float weights[8]{};
};
Samples samples(Clock::time_point now);
bool capture(ID3D11ShaderResourceView* source, unsigned frames, Clock::time_point now);
ID3D11ShaderResourceView* view();
void reset();
void release();
}
