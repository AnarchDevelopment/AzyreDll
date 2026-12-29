#pragma once

#include <chrono>
#include <cstdint>
#include <cstddef>

namespace mc::dx11 {

inline constexpr std::size_t kPresent1Slot = 22;

// Use the end of the first successful Present as the baseline. N further
// completions then cover exactly N frame intervals, even at low frame rates.
struct FrameMeter
{
    using Clock = std::chrono::steady_clock;
    Clock::time_point start{}, last{};
    unsigned intervals = 0;
    float fps = 0;
    bool started = false;

    void reset() { *this = {}; }

    // UI time is separate from FPS. Keep ticks bounded after alt-tab or a long load.
    static float delta(Clock::time_point previous, Clock::time_point now)
    {
        if (previous == Clock::time_point{} || now <= previous)
            return 1.f / 60.f;
        const float seconds = std::chrono::duration<float>(now - previous).count();
        return seconds > 0.2f ? 0.2f : seconds;
    }

    void sample(Clock::time_point now)
    {
        if (!started || now - last > std::chrono::seconds(2))
        {
            reset();
            started = true;
            start = last = now;
            return;
        }
        last = now;
        ++intervals;
        const auto elapsed = now - start;
        if (elapsed >= std::chrono::milliseconds(500))
        {
            fps = intervals / std::chrono::duration<float>(elapsed).count();
            start = now;
            intervals = 0;
        }
    }
};

// Render thread only. These count accepted game frames, not monitor refreshes.
float presentedFps();
std::uint64_t presentedFrames();
bool present1Installed();

} // namespace mc::dx11
