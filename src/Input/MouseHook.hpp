#pragma once

namespace mc::mousehook {

// Prefer RAW motion. Use native relative motion only if RAW was empty.
void consumeMotion(int& dx, int& dy);
bool install();
void uninstall();

}
