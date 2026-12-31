#pragma once
#include <imgui.h>

namespace mc::arraybloom {
// Between begin and end, draw the mask in local coordinates starting at (0,0).
bool begin(ImDrawList* draw, int width, int height);
void end(ImDrawList* draw, ImVec2 origin, int width, int height, float opacity);
void release();
}
