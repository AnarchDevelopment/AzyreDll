// Standalone Windows SDK test. Build with cl /std:c++20 /EHsc tests/FrameStats.cpp
#define CINTERFACE
#include <dxgi1_2.h>
#include "../src/Render/FrameStats.hpp"
#include "../src/Render/FrameBudget.hpp"

#include <cassert>
#include <cmath>

using namespace std::chrono_literals;
using mc::dx11::FrameMeter;

static_assert(offsetof(IDXGISwapChain1Vtbl, Present1) == mc::dx11::kPresent1Slot * sizeof(void*));

int main()
{
    const auto start = FrameMeter::Clock::time_point{} + 1s;
    FrameMeter meter;
    for (int hz : {30, 60, 144, 240, 360})
    {
        meter.reset();
        meter.sample(start);
        assert(meter.fps == 0);
        for (int i = 1; i <= hz; ++i)
            meter.sample(start + std::chrono::nanoseconds(1'000'000'000LL * i / hz));
        assert(std::abs(meter.fps - hz) < 0.01f);
    }
    meter.sample(start + 5s);
    assert(meter.fps == 0);
    meter.sample(start + 5100ms);
    meter.sample(start + 5500ms);
    assert(meter.fps == 4.f);
    assert(std::abs(FrameMeter::delta(start, start + 5ms) - 0.005f) < 0.000001f);
    assert(FrameMeter::delta(start, start + 5s) == 0.2f);
    assert(FrameMeter::delta(start, start) > 0.f);

    for (float gain : {0.30f, 0.55f, 0.77f})
    {
        for (float hz : {30.f, 60.f, 90.f, 120.f, 144.f, 240.f, 360.f})
        {
            const float scale = mc::pacing::mouseScale(gain, hz);
            assert(std::abs(scale * hz - (std::min)(hz, 60.f)) < 0.001f);
        }
    }
    assert(mc::pacing::mouseScale(0.f, 144.f) == 1.f);
    assert(mc::pacing::mouseScale(0.5f, NAN) == 1.f);

    mc::pacing::MouseResponse mouse;
    double time = 0;
    std::uint64_t frames = 0;
    auto run = [&](int hz, bool moving) {
        time += 1.0 / 60;
        frames += hz / 60;
        const float value = mouse.update(time, frames, 0.572f);
        if (moving)
            mouse.motion = time;
        return value;
    };
    for (int i = 0; i < 300; ++i)
        run(180, true);
    const float steady = mouse.scale;
    assert(std::abs(steady - 1.f / 3) < 0.012f);
    // Repeated short bursts and dips during a continuous mouse sweep.
    for (int i = 0; i < 240; ++i)
        assert(run((i / 10) % 2 ? 120 : 240, true) == steady);
    // A sustained change of cadence should converge even without a pause.
    for (int i = 0; i < 360; ++i)
    {
        const float previous = mouse.scale;
        const float next = run(60, true);
        assert(std::abs(next - previous) < 0.03f);
    }
    assert(mouse.scale > 0.96f);
    for (int i = 0; i < 360; ++i)
        run(240, false);
    assert(std::abs(mouse.scale - 0.25f) < 0.01f);
    const float beforePause = mouse.scale;
    assert(mouse.update(time + 5, frames, 0.572f) == beforePause);

    mc::pacing::InputBatch input;
    assert(!input.canReuse());
    input.observe(false);
    assert(input.canReuse());
    for (int i = 0; i < 1000; ++i)
    {
        input = {};
        input.observe(true);
        input.observe(false);
        assert(!input.canReuse());
    }

    mc::pacing::FrameBudget budget;
    assert(budget.begin(16.67));
    assert(budget.fits(8.0, 8.0)); // the old 14 ms ceiling rejected this
    assert(!budget.fits(10.0, 10.0));
    budget.observe(5.0);
    assert(budget.fits(9.0, 9.0));
    assert(!budget.fits(16.5, 2.0));
    assert(!budget.begin(33.33)); // missed refresh
    assert(!budget.begin(800.0)); // pause
    assert(budget.extraCost == 0);
    assert(budget.begin(6.94)); // 144 Hz
    assert(budget.fits(3.0, 3.0));
    assert(!budget.fits(4.5, 4.5));

    mc::pacing::FrameBudget fast;
    assert(fast.begin(16.67));
    fast.observe(6.0);
    assert(!fast.fits(12.0, 6.0));
    assert(fast.fits(12.0, 6.0, true)); // extra frame with small predicted overrun
    assert(!fast.fits(15.5, 6.0, true));
    assert(!fast.begin(33.3));
    assert(fast.begin(16.67));
    assert(!fast.fits(12.0, 6.0, true)); // back off after a missed refresh
    for (int i = 0; i < 5; ++i)
        assert(fast.begin(16.67));
    assert(fast.fits(12.0, 6.0, true));
    assert(fast.fits(11.8, 11.8, true, true));
    assert(!fast.fits(11.8, 11.8, true, false));
    assert(!fast.fits(15.0, 15.0, true, true));
    fast.observe(27.0);
    assert(fast.extraCost < 7.1);
    assert(!fast.fits(20.0, 2.0, true));
}
