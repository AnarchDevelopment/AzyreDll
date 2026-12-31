#include "Render/BlurHelper/MotionTiming.hpp"
#include <cassert>
#include <cmath>

int main()
{
    using namespace mc::blur::motion;
    for (float strength : {0.1f, 0.6f, 0.99f})
    {
        const float expected = retention(strength, 0.1f);
        for (int frames : {3, 6, 12, 24, 36})
        {
            float result = 1.f;
            for (int i = 0; i < frames; ++i)
                result *= retention(strength, 0.1f / frames);
            assert(std::abs(result - expected) < 0.00001f);
        }
        float mixed = retention(strength, 0.005f) * retention(strength, 0.025f)
                    * retention(strength, 0.07f);
        assert(std::abs(mixed - expected) < 0.00001f);
    }
    assert(retention(0.9f, 0.125f) == 0.f);
    Scene a{1, 2}, b = a;
    a.yaw = 179.f;
    b.yaw = -179.f;
    assert(!discontinuity(a, b));
    b.pitch = 80.f;
    assert(discontinuity(a, b));
    b = a;
    b.x = 12.f;
    assert(discontinuity(a, b));
    b = a;
    b.perspective = 1;
    assert(discontinuity(a, b));
    b = a;
    ++b.player;
    assert(discontinuity(a, b));
    b = a;
    ++b.level;
    assert(discontinuity(a, b));
}
