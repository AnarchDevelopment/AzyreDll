#pragma once

#include <string>
#include <vector>

namespace mc::gui::sLGlass {

// Independent Apple-inspired Liquid Glass interface and control set.
void render(float anim);

bool combo(const char* label, int* currentItem, const std::vector<std::string>& items);
bool toggle(const char* label, bool* value);
bool slider(const char* label, float* value, float minValue, float maxValue,
            const char* format, bool integer);
bool inputText(const char* label, char* buffer, size_t size);
bool colorEdit3(const char* label, float* color, int components);

}
