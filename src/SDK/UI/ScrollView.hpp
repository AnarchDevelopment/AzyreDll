#pragma once

namespace mc::scrollview {

// Smooths native Bedrock ScrollViewComponent wheel movement. This is separate
// from the Azyre menu's own ImGui scrolling.
void setSmoothScrolling(bool enabled);
bool smoothScrolling();
bool install();
void uninstall();

} // namespace mc::scrollview
