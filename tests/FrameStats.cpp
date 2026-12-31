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

    // Simulate the native additive path with its conditional clear skipped.
    for (int extras = 0; extras <= 15; ++extras)
    {
        mc::pacing::TurnDelta pending{}, total{};
        auto turn = [&](float pitch, float yaw) {
            if (mc::pacing::needsMouseReset(1, pending))
                pending = {};
            const auto delta = mc::pacing::TurnDelta{pitch, yaw}.mouseTurn();
            pending.pitch += delta.pitch;
            pending.yaw += delta.yaw;
            total.pitch += pending.pitch;
            total.yaw += pending.yaw;
        };
        for (int i = 0; i < 100; ++i)
        {
            turn(0.25f, -1.f);
            for (int j = 0; j < (i % 2 ? extras : 0); ++j)
                turn(0.f, 0.f);
            turn(-0.125f, 0.5f);
        }
        assert(total.pitch == 25.f && total.yaw == -100.f);
        assert(!mc::pacing::needsMouseReset(2, pending));
        assert(!mc::pacing::needsMouseReset(3, pending));
    }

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
