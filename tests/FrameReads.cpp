// cl /std:c++20 /O2 /EHsc /DNOMINMAX /I src tests/FrameReads.cpp src/Framework/Memory.cpp
#include "Framework/FrameReads.hpp"
#include "Framework/Memory.hpp"
#include "Input/KeySnapshot.hpp"
#include <windows.h>
#include <cassert>
#include <chrono>
#include <cstdio>

namespace mc::log { void write(const char*, ...) {} }

int main()
{
    mc::input::KeySnapshot keys;
    for (int vk = 0; vk < 256; ++vk)
    {
        keys.update(vk, true);
        assert(keys.pressed(vk) && keys.down(vk) && !keys.released(vk));
        keys.update(vk, true);
        assert(!keys.pressed(vk) && keys.down(vk) && !keys.released(vk));
        keys.update(vk, false);
        assert(!keys.pressed(vk) && !keys.down(vk) && keys.released(vk));
    }
    for (int vk : {VK_LBUTTON, VK_RBUTTON})
    {
        keys.gameplay = true;
        for (int i = 0; i < 1000; ++i)
        {
            keys.update(vk, true);
            if (!keys.pressed(vk) || keys.uiButton(vk, false))
            {
                printf("unexpected routing: key=%d iteration=%d pressed=%d down=%d gameplay=%d\n",
                       vk, i, keys.pressed(vk), keys.down(vk), keys.gameplay);
                return 2;
            }
            keys.update(vk, false);
            assert(keys.released(vk) && !keys.uiButton(vk, false));
        }
        keys.update(vk, true);
        keys.gameplay = false;
        keys.update(vk, true);
        assert(!keys.uiButton(vk, false));
        keys.update(vk, false);
        keys.update(vk, true);
        assert(keys.uiButton(vk, false));
        keys.gameplay = true;
        assert(!keys.uiButton(vk, true));
        keys.update(vk, false);
    }
    using namespace mc::mem;
    auto* data = static_cast<unsigned*>(VirtualAlloc(nullptr, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    assert(data);
    const auto addr = reinterpret_cast<uintptr_t>(data);
    unsigned value{};
    DWORD saved{};
    {
        FrameReads frame;
        assert(rawRead(&value, addr, 4) && value == 0);
        data[0] = 17;
        assert(rawRead(&value, addr, 4) && value == 17);
        assert(frame.misses == 1 && frame.hits == 1);
        assert(VirtualProtect(data + 1024, 4096, PAGE_NOACCESS, &saved));
        assert(!rawRead(&value, addr + 4094, 4));
        assert(VirtualProtect(data, 4096, PAGE_NOACCESS, &saved));
        assert(!rawRead(&value, addr, 4));
        assert(VirtualProtect(data, 8192, PAGE_READWRITE, &saved));
        assert(rawRead(&value, addr, 4) && value == 17 && frame.misses == 2);
    }
    {
        FrameReads frame;
        assert(rawRead(&value, addr, 4) && frame.misses == 1);
    }
    using Clock = std::chrono::steady_clock;
    for (int cached = 0; cached < 2; ++cached)
    {
        const auto start = Clock::now();
        for (int j = 0; j < 200; ++j)
        {
            const auto run = [&]() {
                for (int i = 0; i < 1000; ++i)
                    assert(rawRead(&value, addr + i * 8, 4));
            };
            if (cached) { FrameReads frame; run(); }
            else run();
        }
        printf("1000 reads over two pages, cache=%d: %.4f ms\n", cached,
            std::chrono::duration<double,std::milli>(Clock::now() - start).count() / 200);
    }
    VirtualFree(data, 0, MEM_RELEASE);
}
