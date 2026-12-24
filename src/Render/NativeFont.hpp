#pragma once

struct ImFont;
struct ImFontAtlas;

namespace mc::nativefont {

// Adds the game's bitmap font atlas twice: normal and with its one-texel shadow.
bool load(ImFontAtlas* atlas);
ImFont* regular();
ImFont* shadow();

} // namespace mc::nativefont
