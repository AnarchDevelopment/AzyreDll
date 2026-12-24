#include "ReachOverride.hpp"

#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace mc::reach_override {
namespace {

std::unordered_map<Owner, float> requests;
uintptr_t address = 0;
float originalReach = 3.0f;
float lastApplied = 3.0f;
bool originalValid = false;

void restore()
{
    if (address && originalValid && mem::isReadable(address, sizeof(float)))
    {
        float current = 0.0f;
        if (mem::rawRead(&current, address, sizeof(current)) && current == lastApplied)
            mem::writeImage(address, originalReach);
    }

    address = 0;
    originalValid = false;
    originalReach = 3.0f;
    lastApplied = 3.0f;
}

void apply()
{
    if (requests.empty())
    {
        restore();
        return;
    }

    if (!address || !mem::isReadable(address, sizeof(float)))
        return;

    float desired = originalValid ? originalReach : 3.0f;
    for (const auto& [owner, reach] : requests)
    {
        (void)owner;
        desired = std::max(desired, reach);
    }

    if (mem::writeImage(address, desired))
        lastApplied = desired;
}

} // namespace

void update(Owner owner, float reach)
{
    if (!std::isfinite(reach))
        return;

    const uintptr_t resolved = mem::resolve(off::misc::Reach);
    const uintptr_t imageBase = mem::base();
    const size_t imageSize = mem::size();
    if (!resolved || !imageBase || imageSize < sizeof(float) || resolved < imageBase ||
        resolved - imageBase > imageSize - sizeof(float) ||
        !mem::isReadable(resolved, sizeof(float)))
        return;

    if (!address || resolved != address)
    {
        restore();
        float observed = 0.0f;
        if (!mem::rawRead(&observed, resolved, sizeof(observed)) ||
            !std::isfinite(observed) || std::fabs(observed - 3.0f) > 0.01f)
            return;

        address = resolved;
        originalReach = observed;
        lastApplied = observed;
        originalValid = true;
    }

    requests[owner] = std::clamp(reach, 3.0f, 15.0f);
    apply();
}

void clear(Owner owner)
{
    requests.erase(owner);
    apply();
}

} // namespace mc::reach_override
