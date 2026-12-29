#pragma once

namespace mc::input {

// Refreshed once before ImGui and the module keybinds process this frame.
struct KeySnapshot
{
    bool gameplay = false;
    bool mousePress = false;
    // Bit 0 is this sample and bit 1 is the previous one. One store per
    // key keeps all edge tests tied to the same pair of samples.
    unsigned char state[256]{};
    bool down(int key) const { return (state[key] & 1) != 0; }
    bool pressed(int key) const { return state[key] == 1; }
    bool released(int key) const { return state[key] == 2; }
    void seedHeld(int key) { state[key] = 3; }

    // Entering a UI while holding a gameplay button must not click the
    // widget under the cursor. Leaving the UI releases any held widget.
    bool uiButton(int key, bool previouslySent) const
    {
        return !gameplay && down(key) && (previouslySent || pressed(key));
    }

    void update(int key, bool held)
    {
        state[key] = static_cast<unsigned char>(((state[key] & 1) << 1) | int(held));
    }
};

const KeySnapshot& frameKeys();

}
