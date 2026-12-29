// Standalone test: cl /std:c++20 /EHsc /O2 tests/ChatPresentation.cpp
#include "../src/Modules/impl/Interface/Chat/ChatPresentation.hpp"
#include <cassert>
#include <vector>

using namespace mc::chatui;
int main()
{
    std::vector<int> result;
    const int original[]{3, 2, 2, 1};
    for (bool hudFirst : {false, true})
    {
        result.clear();
        for (bool hud : {hudFirst, !hudFirst})
            visitRows(hud ? 9 : 4, hud, [&](size_t i) {
                assert(!hud && i < 4);
                result.push_back(original[i]);
            });
        assert((result == std::vector<int>{1, 2, 2, 3}));
    }
    assert(arrival(0.f) == 1.f && arrival(0.5f) == 0.f);
    assert(std::abs(arrival(0.05f) - 0.5f) < 0.001f);
    assert(stripScale(0.f, true) == 0.f);
    assert(stripScale(0.13f, true) > 1.f);
    assert(stripScale(0.85f, true) == 1.f);
    assert(stripScale(0.30f, false) == 0.f);
    for (int hz : {30, 60, 120, 240, 360})
    {
        float x = 0;
        for (int i = 0; i < hz / 10; ++i)
            x = followCaret(x, 100.f, 1.f / hz);
        assert(std::abs(x - followCaret(0.f, 100.f, 0.1f)) < 0.001f);
        assert(followCaret(x, 5.f, 0.01f) < x);
    }
}
