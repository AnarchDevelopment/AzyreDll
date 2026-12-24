#pragma once

namespace mc::reach_override {

enum class Owner
{
    ReachModule,
};

// Temporarily overrides the game's shared reach float at base+0xB52A70.
// The original value is restored when the final owner clears its request.
void update(Owner owner, float reach);
void clear(Owner owner);

} // namespace mc::reach_override
