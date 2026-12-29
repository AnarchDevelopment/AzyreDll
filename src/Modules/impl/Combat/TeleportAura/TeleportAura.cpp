#include "TeleportAura.hpp"

#include "Features/Friends.hpp"
#include "Framework/Math.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Theme.hpp"
#include "GUI/Widgets.hpp"
#include "Modules/ModuleManager.hpp"
#include "SDK/Client/Camera.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Network/Packets/InteractPacket.hpp"
#include "SDK/Network/Packets/MovePlayerPacket.hpp"
#include "SDK/UI/Hooks/ChatHook.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace mc {

namespace {

struct GridPos
{
    int x = 0;
    int y = 0;
    int z = 0;

    bool operator==(const GridPos& other) const
    {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct GridPosHash
{
    size_t operator()(const GridPos& p) const
    {
        return static_cast<size_t>(static_cast<uint32_t>(p.x) * 73856093u) ^
               static_cast<size_t>(static_cast<uint32_t>(p.y) * 19349663u) ^
               static_cast<size_t>(static_cast<uint32_t>(p.z) * 83492791u);
    }
};

struct OpenNode
{
    GridPos pos{};
    float priority = 0.0f;
};

struct OpenNodeLater
{
    bool operator()(const OpenNode& a, const OpenNode& b) const
    {
        return a.priority > b.priority;
    }
};

constexpr size_t kMaxPathNodes = 4096;
constexpr size_t kMaxWaypoints = 96;
constexpr float kMaxRange = 100.0f;
constexpr int kPassableIds[] = {
    0,   // air
    6,   // sapling
    8, 9, 10, 11, // water and lava
    31, 32, 37, 38, 39, 40, // plants, flowers and mushrooms
    50,  // torch
    59,  // crops
    63, 68, // signs
    65,  // ladder
    66,  // rail
    78,  // snow layer
    83,  // sugar cane
};

bool isPassableId(int id)
{
    if (id < 0)
        return false; // unloaded/unknown block data is never treated as air
    if (id == 106 || id == 111 || id == 175)
        return true;
    for (int known : kPassableIds)
    {
        if (id == known)
            return true;
    }
    return false;
}

float heuristic(const GridPos& a, const GridPos& b)
{
    const float dx = static_cast<float>(a.x - b.x);
    const float dy = static_cast<float>(a.y - b.y);
    const float dz = static_cast<float>(a.z - b.z);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

Vec3 feetPosition(const Actor& actor)
{
    const Vec3 exact = actor.posExact();
    return {exact.x, actor.pos().y, exact.z};
}

Vec3 centeredCell(const GridPos& p)
{
    return {static_cast<float>(p.x) + 0.5f,
            static_cast<float>(p.y),
            static_cast<float>(p.z) + 0.5f};
}

} // namespace

TeleportAura::TeleportAura()
    : Module("TeleportAura", "Pathfinds to a target, attacks, then returns along the same route",
             Category::Combat, 0)
{
    markHasSettings();
}

void TeleportAura::onEnable()
{
    for (const char* conflictName : {"Blink", "FakeLag"})
    {
        Module* conflict = ModuleManager::get().find(conflictName);
        if (conflict && conflict->enabled())
        {
            chathook::display(std::string("§7[§cTeleportAura§7]§f Disabled: turn off ") +
                              conflictName + " first.");
            setEnabled(false);
            return;
        }
    }

    if (!chathook::install())
    {
        chathook::display("§7[§cTeleportAura§7]§f Could not initialize movement packet capture.");
        setEnabled(false);
        return;
    }

    packets::MovePlayerPacket::setTemplateCaptureEnabled(true);
    dimension_ = Game::get().levelAddr();
    targetAddress_ = 0;
    lastMultipleTargetAddress_ = 0;
    lastTargetUpdate_ = {};
    nextAttackAt_ = {};
    path_.clear();
}

void TeleportAura::onDisable()
{
    packets::MovePlayerPacket::setTemplateCaptureEnabled(false);
    targetAddress_ = 0;
    lastMultipleTargetAddress_ = 0;
    path_.clear();
    lastTargetUpdate_ = {};
    nextAttackAt_ = {};
}

bool TeleportAura::buildPath(const Vec3& start, const Vec3& target,
                             std::vector<Vec3>& out) const
{
    out.clear();
    if (!std::isfinite(start.x) || !std::isfinite(start.y) ||
        !std::isfinite(start.z) || !std::isfinite(target.x) ||
        !std::isfinite(target.y) || !std::isfinite(target.z))
        return false;

    const BlockSource blocks = Game::get().blockSource();
    if (!blocks.valid())
        return false;

    // Cache block lookups for this A* run; neighboring nodes repeatedly query
    // the same feet/head/support cells.
    std::unordered_map<BlockPos, int, BlockPosHash> blockCache;
    auto blockId = [&](int x, int y, int z) {
        const BlockPos key{x, y, z};
        auto it = blockCache.find(key);
        if (it != blockCache.end())
            return it->second;
        const int id = blocks.getBlockId(x, y, z);
        blockCache.emplace(key, id);
        return id;
    };
    auto walkable = [&](const GridPos& p) {
        if (p.y < -63 || p.y > 319)
            return false;
        const int feet = blockId(p.x, p.y, p.z);
        const int head = blockId(p.x, p.y + 1, p.z);
        const int floor = blockId(p.x, p.y - 1, p.z);
        if (!isPassableId(feet) || !isPassableId(head) || floor <= 0 ||
            !blocks.hasCollisionDescriptor(floor) ||
            isPassableId(floor))
            return false;
        // Rise deliberately excludes fence/wall tops as walkable supports.
        return floor != 85 && floor != 113 && floor != 139;
    };

    GridPos startCell{static_cast<int>(std::floor(start.x)),
                      static_cast<int>(std::floor(start.y)),
                      static_cast<int>(std::floor(start.z))};
    GridPos goalCell{static_cast<int>(std::floor(target.x)),
                     static_cast<int>(std::floor(target.y)),
                     static_cast<int>(std::floor(target.z))};

    // Rise moves the start up one cell when the player's current feet block
    // is solid (for example, while clipped into a block).
    if (!isPassableId(blockId(startCell.x, startCell.y, startCell.z)))
        ++startCell.y;
    if (!walkable(startCell))
        return false;

    std::priority_queue<OpenNode, std::vector<OpenNode>, OpenNodeLater> open;
    std::unordered_map<GridPos, float, GridPosHash> cost;
    std::unordered_map<GridPos, GridPos, GridPosHash> parent;
    std::unordered_set<GridPos, GridPosHash> closed;
    open.push({startCell, heuristic(startCell, goalCell)});
    cost.emplace(startCell, 0.0f);

    static constexpr GridPos neighbors[] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1},
        {0, 1, 0}, {0, -1, 0},
    };

    GridPos reached{};
    bool found = false;
    size_t visited = 0;
    while (!open.empty() && visited < kMaxPathNodes)
    {
        const GridPos current = open.top().pos;
        open.pop();
        if (!closed.insert(current).second)
            continue;
        ++visited;

        const float dx = static_cast<float>(current.x - goalCell.x);
        const float dy = static_cast<float>(current.y - goalCell.y);
        const float dz = static_cast<float>(current.z - goalCell.z);
        if (current == goalCell || dx * dx + dy * dy + dz * dz <= 9.5f)
        {
            reached = current;
            found = true;
            break;
        }

        const float currentCost = cost[current];
        for (const GridPos& step : neighbors)
        {
            GridPos next{current.x + step.x, current.y + step.y,
                         current.z + step.z};
            if (closed.contains(next) || !walkable(next))
                continue;

            const float stepCost = step.y == 0 ? 1.0f : 1.2f;
            const float nextCost = currentCost + stepCost;
            auto old = cost.find(next);
            if (old != cost.end() && nextCost >= old->second)
                continue;
            cost[next] = nextCost;
            parent[next] = current;
            open.push({next, nextCost + heuristic(next, goalCell)});
        }
    }

    if (!found)
        return false;

    std::vector<GridPos> cells;
    for (GridPos p = reached; !(p == startCell);)
    {
        cells.push_back(p);
        auto it = parent.find(p);
        if (it == parent.end())
            return false;
        p = it->second;
    }
    std::reverse(cells.begin(), cells.end());

    // Compress straight cardinal runs into safe, bounded waypoints. Rise also
    // simplifies its A* output before sending packets, with a 9.5-block cap.
    std::vector<GridPos> compressed;
    for (size_t i = 0; i < cells.size();)
    {
        size_t end = i;
        if (i + 1 < cells.size())
        {
            const int dx = cells[i].x - (i == 0 ? startCell.x : cells[i - 1].x);
            const int dy = cells[i].y - (i == 0 ? startCell.y : cells[i - 1].y);
            const int dz = cells[i].z - (i == 0 ? startCell.z : cells[i - 1].z);
            if (std::abs(dx) + std::abs(dy) + std::abs(dz) == 1)
            {
                while (end + 1 < cells.size() &&
                       cells[end + 1].x - cells[end].x == dx &&
                       cells[end + 1].y - cells[end].y == dy &&
                       cells[end + 1].z - cells[end].z == dz &&
                       end + 1 - i < 9)
                    ++end;
            }
        }
        compressed.push_back(cells[end]);
        i = end + 1;
    }

    if (compressed.size() > kMaxWaypoints)
        return false;
    out.reserve(compressed.size() + 1);
    for (const GridPos& cell : compressed)
        out.push_back(centeredCell(cell));

    // Rise adds the exact entity position as the terminal waypoint.
    if (out.empty() || distance3D(out.back(), target) > 0.05f)
        out.push_back(target);
    return out.size() <= kMaxWaypoints;
}

bool TeleportAura::attackAlongPath(const Actor& target, const Vec3& home,
                                   uint64_t expectedRuntimeId,
                                   const std::vector<Vec3>& path)
{
    std::vector<Vec3> travelled;
    travelled.reserve(path.size());
    bool reachedTarget = !path.empty();
    for (const Vec3& waypoint : path)
    {
        if (!reachedTarget || !Game::get().localFound() || !target.valid() ||
            target.runtimeId() != expectedRuntimeId ||
            !packets::MovePlayerPacket::sendPosition(waypoint, true))
        {
            reachedTarget = false;
            break;
        }
        travelled.push_back(waypoint);
    }

    bool attacked = false;
    if (reachedTarget && target.valid() &&
        target.runtimeId() == expectedRuntimeId)
    {
        attacked = packets::InteractPacket::sendAttack(target);
        if (attacked)
            (void)Game::get().localPlayer().swingAtCadence();
    }

    // Always try to return, including a partial route or a failed attack.
    for (auto it = travelled.rbegin(); it != travelled.rend(); ++it)
        (void)packets::MovePlayerPacket::sendPosition(*it, true);
    if (!travelled.empty())
        (void)packets::MovePlayerPacket::sendPosition(home, true);
    return attacked;
}

void TeleportAura::onFrame(float /*dt*/)
{
    Game& game = Game::get();
    if (!game.localFound() || menu::visible() || game.client().chatOpen())
    {
        targetAddress_ = 0;
        path_.clear();
        return;
    }

    const uintptr_t dimension = game.levelAddr();
    if (dimension_ && dimension && dimension != dimension_)
    {
        dimension_ = dimension;
        targetAddress_ = 0;
        lastMultipleTargetAddress_ = 0;
        path_.clear();
        nextAttackAt_ = {};
    }
    else if (!dimension_)
    {
        dimension_ = dimension;
    }

    const auto now = std::chrono::steady_clock::now();
    if (lastTargetUpdate_.time_since_epoch().count() != 0 &&
        now - lastTargetUpdate_ < std::chrono::milliseconds(10))
        return;
    lastTargetUpdate_ = now;

    LocalPlayer local = game.localPlayer();
    if (!local.valid() || !local.isLocal())
        return;
    const Vec3 home = feetPosition(local);

    std::vector<std::pair<float, Actor>> candidates;
    // Match Rise's target pipeline: take a stable player list first, then
    // validate each entity before reading its identity, name, or position.
    // The live vector reference can be replaced by the asynchronous scanner.
    const std::vector<Actor> remoteSnapshot = game.remotePlayersSnapshot();
    for (const Actor& candidate : remoteSnapshot)
    {
        if (!candidate.valid() || candidate.address() == local.address())
            continue;
        const uint64_t runtimeId = candidate.runtimeId();
        if (!runtimeId || runtimeId == UINT64_MAX)
            continue;
        const std::string name = candidate.name();
        if (name.empty() || friends::isFriend(name))
            continue;
        const float distance = distance3D(home, feetPosition(candidate));
        if (!std::isfinite(distance) || distance < 0.1f || distance > range_)
            continue;
        candidates.emplace_back(distance, candidate);
    }
    if (candidates.empty())
    {
        targetAddress_ = 0;
        lastMultipleTargetAddress_ = 0;
        path_.clear();
        return;
    }
    std::sort(candidates.begin(), candidates.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });

    const float attackInterval = 1000.0f / clampf(aps_, 1.0f, 30.0f);
    const auto period = std::chrono::duration_cast<
        std::chrono::steady_clock::duration>(
            std::chrono::duration<float, std::milli>(attackInterval));
    if (nextAttackAt_.time_since_epoch().count() != 0 && now < nextAttackAt_)
        return;

    // Multiple mode cycles through the three nearest targets, one complete
    // route per APS interval. Sending several full teleport-and-return routes
    // in one Present frame floods movement packets and starves other modules.
    size_t selected = 0;
    const size_t eligibleCount = mode_ == 1
        ? std::min<size_t>(candidates.size(), 3) : 1;
    if (mode_ == 1 && eligibleCount > 1)
    {
        for (size_t i = 0; i < eligibleCount; ++i)
        {
            if (candidates[i].second.address() == lastMultipleTargetAddress_)
            {
                selected = (i + 1) % eligibleCount;
                break;
            }
        }
    }
    Actor target = candidates[selected].second;
    lastMultipleTargetAddress_ = target.address();
    if (!target.valid())
    {
        targetAddress_ = 0;
        path_.clear();
        nextAttackAt_ = now + std::chrono::milliseconds(50);
        return;
    }

    const uint64_t expectedRuntimeId = target.runtimeId();
    if (!expectedRuntimeId || expectedRuntimeId == UINT64_MAX)
    {
        targetAddress_ = 0;
        path_.clear();
        nextAttackAt_ = now + std::chrono::milliseconds(50);
        return;
    }

    const Vec3 destination = feetPosition(target);
    std::vector<Vec3> route;
    if (!buildPath(home, destination, route))
    {
        targetAddress_ = 0;
        path_.clear();
        nextAttackAt_ = now + std::chrono::milliseconds(50);
        return;
    }

    targetAddress_ = target.address();
    pathOrigin_ = home;
    path_ = route;
    const bool sentAny = attackAlongPath(target, home, expectedRuntimeId, route);
    if (sentAny)
    {
        if (nextAttackAt_.time_since_epoch().count() == 0)
            nextAttackAt_ = now + period;
        else
        {
            do
                nextAttackAt_ += period;
            while (nextAttackAt_ <= now);
        }
    }
    else
    {
        nextAttackAt_ = now + std::min(
            period,
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::milliseconds(50)));
    }
    if (!sentAny)
    {
        targetAddress_ = 0;
        path_.clear();
    }
}

void TeleportAura::onRender()
{
    if (!renderPath_ || targetAddress_ == 0 || path_.empty() ||
        !Game::get().localFound())
        return;

    LocalPlayer local = Game::get().localPlayer();
    Actor target(targetAddress_);
    if (!local.valid() || !target.valid() || !Game::get().client().valid())
        return;
    const CameraView camera = getCameraView(local, Game::get().client());
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImVec2 previous{};
    Vec3 projected{};
    if (!camera.project(pathOrigin_, projected))
        return;
    previous = ImVec2(projected.x, projected.y);
    const ImU32 color = theme::AccentU32(0.85f);
    for (const Vec3& point : path_)
    {
        if (!camera.project(point, projected))
            continue;
        const ImVec2 current(projected.x, projected.y);
        draw->AddLine(previous, current, color, 1.5f);
        previous = current;
    }
}

void TeleportAura::drawSettings()
{
    static const char* modes[] = {"Single", "Multiple"};
    widgets::CCombo("Mode##ta", &mode_, modes, 2);
    widgets::CSlider("Range##ta", &range_, 3.0f, kMaxRange, "%.1f");
    widgets::CSlider("APS##ta", &aps_, 1.0f, 30.0f, "%.1f");
    widgets::Checkbox("Render Path##ta", &renderPath_);
    if (mode_ == 1)
        ImGui::TextDisabled("Multiple mode cycles through the 3 nearest targets.");
}

std::string TeleportAura::suffix() const
{
    char text[48]{};
    std::snprintf(text, sizeof(text), "%.0fm %.0fAPS %s", range_, aps_,
                  mode_ == 1 ? "Multiple" : "Single");
    return text;
}

nlohmann::json TeleportAura::saveSettings() const
{
    return nlohmann::json{
        {"range", range_}, {"aps", aps_}, {"mode", mode_},
        {"renderPath", renderPath_},
    };
}

void TeleportAura::loadSettings(const nlohmann::json& j)
{
    range_ = clampf(j.value("range", range_), 3.0f, kMaxRange);
    aps_ = clampf(j.value("aps", aps_), 1.0f, 30.0f);
    mode_ = std::clamp(j.value("mode", mode_), 0, 1);
    renderPath_ = j.value("renderPath", renderPath_);
}

MC_REGISTER_MODULE(TeleportAura);

}
