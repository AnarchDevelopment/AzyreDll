#pragma once

#include <cstddef>
#include <cstdint>

namespace mc::off::camera {

// movss xmm0,[rcx+1A4h]; ret
inline constexpr uint8_t ZoomFovPattern[] = {0xF3,0x0F,0x10,0x81,0xA4,0x01,0x00,0x00,0xC3};
inline constexpr size_t ZoomOverwrittenBytes = 8;
inline constexpr size_t ZoomJumpInstructionOffset = 8;
inline constexpr size_t ZoomJumpRipAfterInstruction = 13;
inline constexpr size_t ZoomFovSlotOffset = 16;
inline constexpr size_t ZoomCaveSize = 32;
inline constexpr float ZoomFixedFov = 30.0f;

}
