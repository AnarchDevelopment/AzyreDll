#pragma once

#include <array>

namespace mc::nativecam {

// Installs the hook for LevelRenderer's native camera builder. The captured
// matrix is read-only and is consumed by the overlay on the next Present.
bool install();
void uninstall();

// Returns the most recently built native world-to-view matrix. The function
// deliberately returns false until the game has rendered one camera frame.
bool readView(std::array<float, 16>& out);

// Partial tick passed to CameraBuildView. The actor renderer uses the same
// value to interpolate Actor+0x18 (previous) toward Actor+0x0C (current).
float renderAlpha();

} // namespace mc::nativecam
