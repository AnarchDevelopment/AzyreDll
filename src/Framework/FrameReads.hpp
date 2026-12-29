#pragma once

#include <cstddef>
#include <cstdint>

namespace mc::mem {

// Only rawRead may reuse these page checks. The bytes themselves are
// always copied live under SEH. Explicit pointer validation stays uncached.
class FrameReads
{
public:
    FrameReads();
    ~FrameReads();
    FrameReads(const FrameReads&) = delete;
    FrameReads& operator=(const FrameReads&) = delete;

    unsigned hits = 0;
    unsigned misses = 0;

private:
    friend bool rawRead(void*, uintptr_t, size_t);
    FrameReads* previous_;
    uintptr_t pages_[256]{};
};

}
