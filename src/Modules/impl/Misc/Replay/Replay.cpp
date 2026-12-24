#include "Replay.hpp"

#include "Config/Config.hpp"
#include "Features/ReplayCapture.hpp"
#include "Features/ECS/ECS.hpp"
#include "Framework/Log.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Core/Game.hpp"

#include <imgui.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <nlohmann/json.hpp>

namespace mc
{
namespace
{
std::string utcTimestamp()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    gmtime_s(&tm, &now);
    char value[32]{};
    std::strftime(value, sizeof(value), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return value;
}

std::string localTimestamp()
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char value[48]{};
    std::snprintf(value, sizeof(value), "%04u-%02u-%02u_%02u-%02u-%02u-%03u",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
        time.wSecond, time.wMilliseconds);
    return value;
}

void writeActor(nlohmann::json& out, const Actor& actor, bool local)
{
    if (!actor.valid())
        return;
    const Vec3 position = actor.posExact();
    const Vec3 velocity = actor.velocity();
    out = {
        {"runtime_id", actor.runtimeId()},
        {"local", local},
        {"name", actor.name()},
        {"position", {position.x, position.y, position.z}},
        {"rotation", {actor.pitch(), actor.yaw()}},
        {"velocity", {velocity.x, velocity.y, velocity.z}},
        {"height", actor.height()},
        {"on_ground", actor.onGround()},
        {"hurt", actor.isHurt()},
    };
    if (local)
    {
        const LocalPlayer player{actor.address()};
        const ItemInstance held = player.heldItem();
        out["health"] = actor.currentHealth();
        out["selected_slot"] = player.hotbarSlot();
        out["held_item_id"] = held.valid() ? held.itemId() : -1;
        out["using_item"] = player.isUsingItem();
    }
}

bool jsonNumber(const nlohmann::json& value, float& out)
{
    if (!value.is_number()) return false;
    out = value.get<float>();
    return std::isfinite(out);
}

bool readVec3(const nlohmann::json& value, Vec3& out)
{
    return value.is_array() && value.size() >= 3 &&
        jsonNumber(value[0], out.x) && jsonNumber(value[1], out.y) &&
        jsonNumber(value[2], out.z);
}

template <typename ActorSample>
bool parseActor(const nlohmann::json& value, ActorSample& out)
{
    if (!value.is_object() || !value.contains("position") ||
        !readVec3(value["position"], out.position))
        return false;
    if (value.contains("runtime_id") && value["runtime_id"].is_number_unsigned())
        out.runtimeId = value["runtime_id"].get<uint64_t>();
    else if (value.contains("runtime_id") && value["runtime_id"].is_number_integer())
        out.runtimeId = static_cast<uint64_t>(value["runtime_id"].get<int64_t>());
    if (value.contains("name") && value["name"].is_string())
        out.name = value["name"].get<std::string>();
    if (value.contains("velocity")) readVec3(value["velocity"], out.velocity);
    if (value.contains("rotation") && value["rotation"].is_array() &&
        value["rotation"].size() >= 2)
    {
        jsonNumber(value["rotation"][0], out.pitch);
        jsonNumber(value["rotation"][1], out.yaw);
    }
    if (value.contains("height")) jsonNumber(value["height"], out.height);
    if (value.contains("health")) jsonNumber(value["health"], out.health);
    if (value.contains("selected_slot") && value["selected_slot"].is_number_integer())
        out.selectedSlot = value["selected_slot"].get<int>();
    if (value.contains("held_item_id") && value["held_item_id"].is_number_integer())
        out.heldItemId = value["held_item_id"].get<int>();
    if (value.contains("local") && value["local"].is_boolean())
        out.local = value["local"].get<bool>();
    if (value.contains("on_ground") && value["on_ground"].is_boolean())
        out.onGround = value["on_ground"].get<bool>();
    if (value.contains("hurt") && value["hurt"].is_boolean())
        out.hurt = value["hurt"].get<bool>();
    if (value.contains("using_item") && value["using_item"].is_boolean())
        out.usingItem = value["using_item"].get<bool>();
    return out.height >= 0.1f && out.height <= 4.0f;
}
}

Replay::Replay()
    : Module("Replay", "Records and replays scene data or captures MP4 video", Category::Misc)
{
    markHasSettings();
}

std::string Replay::makeOutputPath(const char* extension) const
{
    std::string directory = config::baseDir();
    if (directory.empty())
        return {};
    directory += "\\Replays";
    CreateDirectoryA(directory.c_str(), nullptr);
    return directory + "\\Replay_" + localTimestamp() + extension;
}

void Replay::refreshDataFiles()
{
    replayFilesScanned_ = true;
    replayFileNames_.clear();
    replayFilePaths_.clear();
    const std::string pattern = config::baseDir() + "\\Replays\\Replay_*.azr.jsonl";
    WIN32_FIND_DATAA data{};
    HANDLE search = FindFirstFileA(pattern.c_str(), &data);
    if (search == INVALID_HANDLE_VALUE)
    {
        selectedReplayFile_ = -1;
        return;
    }
    do
    {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        replayFileNames_.emplace_back(data.cFileName);
        replayFilePaths_.push_back(config::baseDir() + "\\Replays\\" + data.cFileName);
    } while (FindNextFileA(search, &data));
    FindClose(search);
    std::vector<size_t> order(replayFileNames_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b)
    {
        return replayFileNames_[a] > replayFileNames_[b];
    });
    std::vector<std::string> names, paths;
    names.reserve(order.size()); paths.reserve(order.size());
    for (size_t i : order)
    {
        names.push_back(std::move(replayFileNames_[i]));
        paths.push_back(std::move(replayFilePaths_[i]));
    }
    replayFileNames_ = std::move(names);
    replayFilePaths_ = std::move(paths);
    selectedReplayFile_ = replayFileNames_.empty() ? -1 : 0;
}

bool Replay::loadDataReplay(const std::string& path)
{
    loadedReplayPath_.clear();
    loadedReplayStartedUtc_.clear();
    replayFrames_.clear();
    replayBlockSnapshots_.clear();
    replayEvents_.clear();
    replayLoadError_.clear();
    playbackPlaying_ = false;
    playbackTimeUs_ = 0;

    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &attributes))
    {
        replayLoadError_ = "Could not read the replay file.";
        return false;
    }
    const uint64_t fileBytes = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) |
        attributes.nFileSizeLow;
    constexpr uint64_t kMaxReplayBytes = 128ull * 1024 * 1024;
    if (fileBytes == 0 || fileBytes > kMaxReplayBytes)
    {
        replayLoadError_ = fileBytes == 0 ? "Replay file is empty." :
            "Replay exceeds the 128 MiB viewer limit.";
        return false;
    }

    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file)
    {
        replayLoadError_ = "Could not open the replay file.";
        return false;
    }
    std::string line;
    if (!std::getline(file, line))
    {
        replayLoadError_ = "Replay header is missing.";
        return false;
    }
    nlohmann::json header;
    try { header = nlohmann::json::parse(line); }
    catch (...) { replayLoadError_ = "Replay header is invalid JSON."; return false; }
    if (!header.is_object() || header.value("format", std::string{}) != "azyre-replay-data" ||
        !header.contains("version") || !header["version"].is_number_integer())
    {
        replayLoadError_ = "File is not an Azyre data replay.";
        return false;
    }
    const int version = header["version"].get<int>();
    if (version < 1 || version > 2)
    {
        replayLoadError_ = "This replay version is not supported.";
        return false;
    }
    if (header.contains("started_utc") && header["started_utc"].is_string())
        loadedReplayStartedUtc_ = header["started_utc"].get<std::string>();

    constexpr size_t kMaxFrames = 750'000;
    constexpr size_t kMaxEvents = 750'000;
    int64_t lastFrameTime = -1;
    while (std::getline(file, line))
    {
        if (line.empty()) continue;
        nlohmann::json row;
        try { row = nlohmann::json::parse(line); }
        catch (...) { continue; }
        if (!row.is_object() || !row.contains("type") || !row["type"].is_string())
            continue;
        const std::string type = row["type"].get<std::string>();
        int64_t timeUs = 0;
        if (row.contains("time_us") && row["time_us"].is_number_integer())
            timeUs = std::max<int64_t>(0, row["time_us"].get<int64_t>());

        if (type == "frame" && row.contains("actors") && row["actors"].is_array())
        {
            if (replayFrames_.size() >= kMaxFrames) break;
            DataFrame frame;
            frame.timeUs = std::max(timeUs, lastFrameTime);
            lastFrameTime = frame.timeUs;
            const size_t count = std::min<size_t>(row["actors"].size(), 512);
            frame.actors.reserve(count);
            for (size_t i = 0; i < count; ++i)
            {
                ActorSample actor;
                if (parseActor(row["actors"][i], actor))
                    frame.actors.push_back(std::move(actor));
            }
            replayFrames_.push_back(std::move(frame));
        }
        else if (type == "block_snapshot" && row.contains("blocks") &&
                 row["blocks"].is_array())
        {
            if (replayBlockSnapshots_.size() >= 500'000) break;
            BlockSnapshot snapshot;
            snapshot.timeUs = timeUs;
            const size_t count = std::min<size_t>(row["blocks"].size(), 4096);
            snapshot.blocks.reserve(count);
            for (size_t i = 0; i < count; ++i)
            {
                const auto& block = row["blocks"][i];
                if (!block.is_array() || block.size() < 4 ||
                    !block[0].is_number_integer() || !block[1].is_number_integer() ||
                    !block[2].is_number_integer() || !block[3].is_number_integer())
                    continue;
                snapshot.blocks.push_back({block[0].get<int>(), block[1].get<int>(),
                    block[2].get<int>(), block[3].get<int>()});
            }
            replayBlockSnapshots_.push_back(std::move(snapshot));
        }
        else if (type != "frame" && type != "block_snapshot" &&
                 replayEvents_.size() < kMaxEvents)
        {
            DataEvent event;
            event.timeUs = timeUs;
            event.type = type;
            if (row.contains("name") && row["name"].is_string())
                event.label = row["name"].get<std::string>();
            else if (row.contains("damage") && row["damage"].is_number())
                event.label = "damage " + std::to_string(row["damage"].get<float>());
            if (row.contains("block_id") && row["block_id"].is_number_integer())
                event.id = row["block_id"].get<int>();
            if (row.contains("position") && row["position"].is_array() &&
                row["position"].size() >= 3 && row["position"][0].is_number_integer() &&
                row["position"][1].is_number_integer() && row["position"][2].is_number_integer())
            {
                event.x = row["position"][0].get<int>();
                event.y = row["position"][1].get<int>();
                event.z = row["position"][2].get<int>();
            }
            replayEvents_.push_back(std::move(event));
        }
    }
    if (replayFrames_.empty())
    {
        replayLoadError_ = "No valid actor frames were found in this replay.";
        return false;
    }
    std::stable_sort(replayBlockSnapshots_.begin(), replayBlockSnapshots_.end(),
        [](const BlockSnapshot& a, const BlockSnapshot& b) { return a.timeUs < b.timeUs; });
    std::stable_sort(replayEvents_.begin(), replayEvents_.end(),
        [](const DataEvent& a, const DataEvent& b) { return a.timeUs < b.timeUs; });
    loadedReplayPath_ = path;
    if (!enabled()) setEnabled(true);
    MC_LOG("[Replay] loaded data replay: %s (%llu frames, %llu events)", path.c_str(),
        static_cast<unsigned long long>(replayFrames_.size()),
        static_cast<unsigned long long>(replayEvents_.size()));
    return true;
}

int64_t Replay::playbackDurationUs() const
{
    int64_t duration = replayFrames_.empty() ? 0 : replayFrames_.back().timeUs;
    if (!replayEvents_.empty()) duration = std::max(duration, replayEvents_.back().timeUs);
    if (!replayBlockSnapshots_.empty())
        duration = std::max(duration, replayBlockSnapshots_.back().timeUs);
    return duration;
}

const Replay::DataFrame* Replay::playbackFrame(int64_t timeUs) const
{
    if (replayFrames_.empty()) return nullptr;
    const auto it = std::upper_bound(replayFrames_.begin(), replayFrames_.end(), timeUs,
        [](int64_t time, const DataFrame& frame) { return time < frame.timeUs; });
    return it == replayFrames_.begin() ? &replayFrames_.front() : &*std::prev(it);
}

void Replay::updatePlayback(float dt)
{
    if (!playbackPlaying_ || replayFrames_.empty()) return;
    static constexpr double speeds[] = {0.25, 0.5, 1.0, 2.0, 4.0};
    const double boundedDt = std::clamp(static_cast<double>(dt), 0.0, 0.1);
    playbackTimeUs_ += static_cast<int64_t>(boundedDt * speeds[
        std::clamp(playbackSpeedIndex_, 0, 4)] * 1'000'000.0);
    if (playbackTimeUs_ >= playbackDurationUs())
    {
        playbackTimeUs_ = playbackDurationUs();
        playbackPlaying_ = false;
    }
}

void Replay::drawPlaybackOverlay()
{
    if (!showPlaybackOverlay_ || replayFrames_.empty()) return;
    const DataFrame* current = playbackFrame(playbackTimeUs_);
    if (!current) return;
    std::vector<ActorSample> displayActors = current->actors;
    const auto next = std::upper_bound(replayFrames_.begin(), replayFrames_.end(), playbackTimeUs_,
        [](int64_t time, const DataFrame& frame) { return time < frame.timeUs; });
    if (next != replayFrames_.end() && next->timeUs > current->timeUs)
    {
        const float alpha = std::clamp(static_cast<float>(playbackTimeUs_ - current->timeUs) /
            static_cast<float>(next->timeUs - current->timeUs), 0.0f, 1.0f);
        for (ActorSample& actor : displayActors)
        {
            const auto match = std::find_if(next->actors.begin(), next->actors.end(),
                [&](const ActorSample& candidate)
                {
                    return actor.runtimeId != 0 ? candidate.runtimeId == actor.runtimeId :
                        (candidate.local == actor.local && candidate.name == actor.name);
                });
            if (match == next->actors.end()) continue;
            actor.position += (match->position - actor.position) * alpha;
            actor.velocity += (match->velocity - actor.velocity) * alpha;
            actor.pitch += (match->pitch - actor.pitch) * alpha;
            actor.yaw = wrapDegrees(actor.yaw + wrapDegrees(match->yaw - actor.yaw) * alpha);
        }
    }
    const auto local = std::find_if(displayActors.begin(), displayActors.end(),
        [](const ActorSample& actor) { return actor.local; });
    if (local == displayActors.end()) return;

    ImGuiIO& io = ImGui::GetIO();
    const float size = 220.0f;
    const ImVec2 pos(io.DisplaySize.x - size - 18.0f, 18.0f);
    const ImVec2 max(pos.x + size, pos.y + size);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(pos, max, IM_COL32(9, 12, 20, 218), 12.0f);
    draw->AddRect(pos, max, IM_COL32(120, 150, 210, 95), 12.0f);

    const ImVec2 center(pos.x + size * 0.5f, pos.y + size * 0.5f + 8.0f);
    const float range = 12.0f;
    const float scale = (size - 36.0f) / (range * 2.0f);
    for (int grid = -2; grid <= 2; ++grid)
    {
        const float offset = grid * range * scale * 0.5f;
        draw->AddLine(ImVec2(center.x + offset, pos.y + 25.0f),
                      ImVec2(center.x + offset, max.y - 12.0f), IM_COL32(255,255,255,16));
        draw->AddLine(ImVec2(pos.x + 12.0f, center.y + offset),
                      ImVec2(max.x - 12.0f, center.y + offset), IM_COL32(255,255,255,16));
    }
    const auto mapPosition = [&](const Vec3& p)
    {
        return ImVec2(center.x + (p.x - local->position.x) * scale,
                      center.y + (p.z - local->position.z) * scale);
    };

    const auto snapshot = std::upper_bound(replayBlockSnapshots_.begin(),
        replayBlockSnapshots_.end(), playbackTimeUs_,
        [](int64_t time, const BlockSnapshot& blockSnapshot)
        { return time < blockSnapshot.timeUs; });
    if (snapshot != replayBlockSnapshots_.begin())
    {
        const BlockSnapshot& visible = *std::prev(snapshot);
        for (const DataBlock& block : visible.blocks)
        {
            if (std::abs(block.y - static_cast<int>(std::floor(local->position.y))) > 1)
                continue;
            const Vec3 blockCenter{block.x + 0.5f, block.y + 0.5f, block.z + 0.5f};
            const ImVec2 p = mapPosition(blockCenter);
            if (p.x < pos.x + 8 || p.x > max.x - 8 || p.y < pos.y + 24 || p.y > max.y - 8)
                continue;
            draw->AddRectFilled(ImVec2(p.x - 3, p.y - 3), ImVec2(p.x + 3, p.y + 3),
                IM_COL32(172, 180, 196, 135), 1.0f);
        }
    }
    const int64_t trailStartUs = std::max<int64_t>(0, playbackTimeUs_ - 1'500'000);
    const auto trailBegin = std::lower_bound(replayFrames_.begin(), replayFrames_.end(),
        trailStartUs, [](const DataFrame& frame, int64_t time)
        { return frame.timeUs < time; });
    for (const ActorSample& actor : displayActors)
    {
        if (actor.local) continue;
        std::vector<ImVec2> trail;
        size_t sample = 0;
        for (auto it = trailBegin; it != replayFrames_.end() && it->timeUs <= playbackTimeUs_; ++it)
        {
            if ((sample++ % 5) != 0) continue;
            const auto historicalActor = std::find_if(it->actors.begin(), it->actors.end(),
                [&](const ActorSample& candidate)
                {
                    return actor.runtimeId != 0 ? candidate.runtimeId == actor.runtimeId :
                        (!candidate.local && candidate.name == actor.name);
                });
            const auto historicalLocal = std::find_if(it->actors.begin(), it->actors.end(),
                [](const ActorSample& candidate) { return candidate.local; });
            if (historicalActor == it->actors.end() || historicalLocal == it->actors.end())
                continue;
            const ImVec2 p(center.x + (historicalActor->position.x - historicalLocal->position.x) * scale,
                           center.y + (historicalActor->position.z - historicalLocal->position.z) * scale);
            if (p.x >= pos.x + 8 && p.x <= max.x - 8 && p.y >= pos.y + 24 && p.y <= max.y - 8)
                trail.push_back(p);
        }
        for (size_t i = 1; i < trail.size(); ++i)
        {
            const int alpha = static_cast<int>(70 + 150 *
                (static_cast<float>(i) / static_cast<float>(trail.size())));
            draw->AddLine(trail[i - 1], trail[i], IM_COL32(82, 182, 255, alpha), 1.5f);
        }
    }
    for (const ActorSample& actor : displayActors)
    {
        const ImVec2 p = mapPosition(actor.position);
        if (p.x < pos.x + 8 || p.x > max.x - 8 || p.y < pos.y + 24 || p.y > max.y - 8)
            continue;
        const ImU32 color = actor.local ? IM_COL32(245, 245, 255, 255) :
            IM_COL32(82, 182, 255, 255);
        draw->AddCircleFilled(p, actor.local ? 5.5f : 4.0f, color, 12);
        if (!actor.local && !actor.name.empty())
            draw->AddText(ImVec2(p.x + 6.0f, p.y - 6.0f), IM_COL32(232, 238, 250, 220),
                actor.name.c_str());
    }
    draw->AddText(ImVec2(pos.x + 12, pos.y + 8), IM_COL32(230, 235, 247, 255),
        "DATA REPLAY");
    draw->AddText(ImVec2(pos.x + 12, max.y - 20), IM_COL32(173, 184, 207, 230),
        "Top-down | 24 block range");
}

bool Replay::startRecording()
{
    if (dataRecording_ || replay::videoState() == replay::VideoState::Starting ||
        replay::videoState() == replay::VideoState::Recording ||
        replay::videoState() == replay::VideoState::Stopping)
        return false;

    if (mode_ == 0)
    {
        Game& game = Game::get();
        if (!game.localFound() || !game.localPlayer().valid())
            return false;

        outputPath_ = makeOutputPath(".azr.jsonl");
        if (outputPath_.empty())
            return false;
        dataFile_.open(outputPath_, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!dataFile_)
            return false;
        const LocalPlayer recordingPlayer = game.localPlayer();
        const Vec3 startPosition = recordingPlayer.posExact();
        nlohmann::json header = {
            {"format", "azyre-replay-data"},
            {"version", 2},
            {"started_utc", utcTimestamp()},
            {"local_player", recordingPlayer.name()},
            {"start_position", {startPosition.x, startPosition.y, startPosition.z}},
            {"sample_rate_hz", dataSampleRateHz_},
            {"capture_blocks", captureBlocks_},
            {"contents", {"actor transforms and state", "local health, hotbar and item use", "nearby block snapshots", "player lifecycle", "local hurt events"}},
        };
        dataFile_ << header.dump() << '\n';
        auto& dispatcher = ecs::get().dispatcher;
        dispatcher.sink<ecs::BlockPlacedEvent>().connect<&Replay::onBlockPlaced>(*this);
        dispatcher.sink<ecs::BlockBrokenEvent>().connect<&Replay::onBlockBroken>(*this);
        dispatcher.sink<ecs::PlayerJoined>().connect<&Replay::onPlayerJoined>(*this);
        dispatcher.sink<ecs::PlayerLeft>().connect<&Replay::onPlayerLeft>(*this);
        dispatcher.sink<ecs::HurtEvent>().connect<&Replay::onHurt>(*this);
        priorBlocksEnabled_ = ecs::get().blocksEnabled();
        ecs::get().setBlocksEnabled(captureBlocks_ || priorBlocksEnabled_);
        dataRecording_ = true;
        frameIndex_ = 0;
        startedAt_ = std::chrono::steady_clock::now();
        lastDataFrame_ = {};
        lastBlockSnapshot_ = {};
        playbackPlaying_ = false;
        MC_LOG("[Replay] data recording started: %s", outputPath_.c_str());
        return true;
    }

    outputPath_ = makeOutputPath(".mp4");
    if (outputPath_.empty() || !replay::startVideo(outputPath_, videoFps_,
                                                   videoBitrateMbps_, captureAudio_))
        return false;
    MC_LOG("[Replay] video capture requested: %s", outputPath_.c_str());
    return true;
}

void Replay::stopRecording()
{
    if (dataRecording_)
    {
        auto& dispatcher = ecs::get().dispatcher;
        dispatcher.sink<ecs::BlockPlacedEvent>().disconnect<&Replay::onBlockPlaced>(*this);
        dispatcher.sink<ecs::BlockBrokenEvent>().disconnect<&Replay::onBlockBroken>(*this);
        dispatcher.sink<ecs::PlayerJoined>().disconnect<&Replay::onPlayerJoined>(*this);
        dispatcher.sink<ecs::PlayerLeft>().disconnect<&Replay::onPlayerLeft>(*this);
        dispatcher.sink<ecs::HurtEvent>().disconnect<&Replay::onHurt>(*this);
        ecs::get().setBlocksEnabled(priorBlocksEnabled_);
        dataFile_.flush();
        dataFile_.close();
        dataRecording_ = false;
        replayFilesScanned_ = false;
        MC_LOG("[Replay] data recording saved: %s (%llu frames)",
            outputPath_.c_str(), static_cast<unsigned long long>(frameIndex_));
    }
    if (replay::videoState() == replay::VideoState::Starting ||
        replay::videoState() == replay::VideoState::Recording)
    {
        replay::stopVideo();
        MC_LOG("[Replay] video capture stopping");
    }
}

void Replay::writeDataEvent(const nlohmann::json& event)
{
    if (!dataRecording_ || !dataFile_) return;
    nlohmann::json line = event;
    if (!line.contains("time_us"))
        line["time_us"] = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - startedAt_).count();
    dataFile_ << line.dump() << '\n';
}

void Replay::onBlockPlaced(const ecs::BlockPlacedEvent& event)
{
    writeDataEvent({{"type", "block_set"}, {"block_id", event.id},
        {"position", {event.pos.x, event.pos.y, event.pos.z}}});
}

void Replay::onBlockBroken(const ecs::BlockBrokenEvent& event)
{
    writeDataEvent({{"type", "block_removed"}, {"block_id", event.id},
        {"position", {event.pos.x, event.pos.y, event.pos.z}}});
}

void Replay::onPlayerJoined(const ecs::PlayerJoined& event)
{
    writeDataEvent({{"type", "player_joined"}, {"name", event.name}});
}

void Replay::onPlayerLeft(const ecs::PlayerLeft& event)
{
    writeDataEvent({{"type", "player_left"}, {"name", event.name}});
}

void Replay::onHurt(const ecs::HurtEvent& event)
{
    writeDataEvent({{"type", "hurt"}, {"damage", event.damage},
        {"entity", static_cast<uint32_t>(event.actor)}});
}

void Replay::onFrame(float dt)
{
    const auto now = std::chrono::steady_clock::now();
    if (dataRecording_)
    {
        if (lastDataFrame_.time_since_epoch().count() == 0 ||
            now - lastDataFrame_ >= std::chrono::microseconds(
                1'000'000 / std::clamp(dataSampleRateHz_, 5, 60)))
        {
            lastDataFrame_ = now;
            writeDataFrame();
        }
    }
    updatePlayback(dt);
}

void Replay::writeDataFrame()
{
    Game& game = Game::get();
    if (!game.localFound())
    {
        stopRecording();
        return;
    }
    const auto now = std::chrono::steady_clock::now();

    nlohmann::json actors = nlohmann::json::array();
    nlohmann::json local;
    writeActor(local, game.localPlayer(), true);
    if (!local.is_null() && !local.empty())
        actors.push_back(std::move(local));

    for (const Actor& actor : game.remotePlayersSnapshot())
    {
        nlohmann::json entry;
        writeActor(entry, actor, false);
        if (!entry.empty())
            actors.push_back(std::move(entry));
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - startedAt_).count();
    nlohmann::json frame = {
        {"type", "frame"},
        {"index", frameIndex_++},
        {"time_us", elapsed},
        {"actors", std::move(actors)},
    };
    dataFile_ << frame.dump() << '\n';
    if (!dataFile_)
    {
        stopRecording();
        return;
    }
    if ((frameIndex_ % 20) == 0)
        dataFile_.flush();

    if (captureBlocks_ && (lastBlockSnapshot_.time_since_epoch().count() == 0 ||
        now - lastBlockSnapshot_ >= std::chrono::milliseconds(500)))
    {
        writeBlockSnapshot(elapsed);
        lastBlockSnapshot_ = now;
    }
}

void Replay::writeBlockSnapshot(int64_t timeUs)
{
    nlohmann::json blocks = nlohmann::json::array();
    const auto view = ecs::get().registry.view<ecs::BlockCoord, ecs::BlockData>();
    for (const auto& [entity, coord, data] : view.each())
    {
        (void)entity;
        if (data.id > 0)
            blocks.push_back({coord.pos.x, coord.pos.y, coord.pos.z, data.id});
    }
    writeDataEvent({{"type", "block_snapshot"}, {"time_us", timeUs},
        {"blocks", std::move(blocks)}});
}

void Replay::onDisable()
{
    stopRecording();
    playbackPlaying_ = false;
}

void Replay::onRender()
{
    drawPlaybackOverlay();
}

void Replay::onShutdown()
{
    stopRecording();
    replay::shutdownVideo();
}

void Replay::drawSettings()
{
    const char* modes[] = {"Data replay (scene timeline)", "Video capture (MP4)"};
    if (widgets::CCombo("Recording Mode##replay", &mode_, modes, 2))
        config::saveAll();

    ImGui::TextDisabled("Files are saved under LocalState\\Azyre\\Replays.");
    ImGui::TextDisabled("Data mode stores player movement, nearby block snapshots and events.");
    if (mode_ == 0)
    {
        ImGui::BeginDisabled(dataRecording_);
        if (widgets::CSlider("Data sampling rate##replay", &dataSampleRateHz_, 5, 60, "%d Hz"))
            config::saveAll();
        if (widgets::Checkbox("Capture nearby blocks##replay", &captureBlocks_))
            config::saveAll();
        ImGui::EndDisabled();
        ImGui::TextDisabled("Block map covers the SDK scan radius around the local player.");
    }
    else
    {
        const char* qualityModes[] = {"Low", "Balanced", "High", "Custom"};
        if (widgets::CSlider("Recording FPS##replay", &videoFps_, 15, 60, "%d FPS"))
            config::saveAll();
        if (widgets::CCombo("Quality preset##replay", &videoQuality_, qualityModes, 4))
        {
            if (videoQuality_ == 0) videoBitrateMbps_ = 4;
            else if (videoQuality_ == 1) videoBitrateMbps_ = 8;
            else if (videoQuality_ == 2) videoBitrateMbps_ = 16;
            config::saveAll();
        }
        ImGui::BeginDisabled(videoQuality_ != 3);
        if (widgets::CSlider("Bitrate##replay", &videoBitrateMbps_, 2, 40, "%d Mbps"))
        {
            videoQuality_ = 3;
            config::saveAll();
        }
        ImGui::EndDisabled();
        if (widgets::Checkbox("Capture system audio##replay", &captureAudio_))
            config::saveAll();
        ImGui::TextDisabled("Audio uses the Windows playback mix and may include other apps.");
    }
    ImGui::TextDisabled("MP4 captures the DX11 swapchain with real-time timestamps.");

    const replay::VideoState video = replay::videoState();
    const bool videoBusy = video == replay::VideoState::Starting ||
        video == replay::VideoState::Recording || video == replay::VideoState::Stopping;
    const bool isRecording = dataRecording_ || videoBusy;
    ImGui::BeginDisabled(isRecording);
    if (ImGui::Button("Start recording##replay"))
    {
        if (!enabled())
            setEnabled(true);
        if (!startRecording())
            ImGui::OpenPopup("Replay start failed##replay");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isRecording);
    if (ImGui::Button("Stop##replay"))
        stopRecording();
    ImGui::EndDisabled();

    if (dataRecording_)
    {
        const double seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - startedAt_).count();
        ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.63f, 1.0f),
            "Recording data: %.1f s | %llu frames", seconds,
            static_cast<unsigned long long>(frameIndex_));
        ImGui::TextWrapped("%s", outputPath_.c_str());
    }
    else if (video == replay::VideoState::Recording || video == replay::VideoState::Stopping)
    {
        ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.63f, 1.0f),
            video == replay::VideoState::Stopping ? "Finalizing MP4..." :
            "Recording video | Dropped frames: %llu",
            static_cast<unsigned long long>(replay::videoDroppedFrames()));
        ImGui::TextWrapped("%s", outputPath_.c_str());
        const std::string captureWarning = replay::videoError();
        if (!captureWarning.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.32f, 1.0f),
                "Capture warning: %s", captureWarning.c_str());
    }
    else if (video == replay::VideoState::Failed)
    {
        const std::string error = replay::videoError();
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.48f, 1.0f), "%s", error.c_str());
    }
    else if (!outputPath_.empty())
    {
        ImGui::TextDisabled("Last file: %s", outputPath_.c_str());
        const std::string captureWarning = replay::videoError();
        if (!captureWarning.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.32f, 1.0f),
                "Capture warning: %s", captureWarning.c_str());
    }

    if (ImGui::BeginPopup("Replay start failed##replay"))
    {
        ImGui::TextDisabled(mode_ == 0
            ? "Enter a world and verify LocalState storage is writable."
            : "Wait for any previous recording to finish and try again.");
        if (ImGui::Button("OK##replay_error"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (mode_ == 0 && !dataRecording_)
    {
        ImGui::SeparatorText("Recorded data");
        if (!replayFilesScanned_) refreshDataFiles();
        if (ImGui::Button("Refresh list##replay")) refreshDataFiles();
        if (!replayFileNames_.empty())
        {
            if (selectedReplayFile_ < 0 ||
                selectedReplayFile_ >= static_cast<int>(replayFileNames_.size()))
                selectedReplayFile_ = 0;
            if (widgets::CCombo("Replay file##replay", &selectedReplayFile_, replayFileNames_) &&
                selectedReplayFile_ >= 0 &&
                selectedReplayFile_ < static_cast<int>(replayFilePaths_.size()))
                replayLoadError_.clear();
            ImGui::SameLine();
            if (ImGui::Button("Load##replay") && selectedReplayFile_ >= 0 &&
                selectedReplayFile_ < static_cast<int>(replayFilePaths_.size()))
                loadDataReplay(replayFilePaths_[selectedReplayFile_]);
        }
        else
        {
            ImGui::TextDisabled("No .azr.jsonl recordings found.");
        }
        if (!replayLoadError_.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.48f, 1.0f), "%s", replayLoadError_.c_str());

        if (!replayFrames_.empty())
        {
            const int64_t duration = std::max<int64_t>(1, playbackDurationUs());
            float progress = std::clamp(static_cast<float>(playbackTimeUs_) /
                static_cast<float>(duration), 0.0f, 1.0f);
            if (widgets::CSlider("Timeline##replay", &progress, 0.0f, 1.0f, "%.3f"))
            {
                playbackTimeUs_ = static_cast<int64_t>(progress * duration);
                playbackPlaying_ = false;
            }
            const char* speedModes[] = {"0.25x", "0.5x", "1x", "2x", "4x"};
            widgets::Checkbox("Play##replay", &playbackPlaying_);
            ImGui::SameLine();
            widgets::CCombo("Speed##replay", &playbackSpeedIndex_, speedModes, 5);
            widgets::Checkbox("Show replay map##replay", &showPlaybackOverlay_);
            if (ImGui::Button("Restart##replay"))
            {
                playbackTimeUs_ = 0;
                playbackPlaying_ = true;
            }

            const DataFrame* frame = playbackFrame(playbackTimeUs_);
            ImGui::Text("%.2f / %.2f s | %llu frames | %llu block snapshots | %llu events",
                playbackTimeUs_ / 1'000'000.0,
                playbackDurationUs() / 1'000'000.0,
                static_cast<unsigned long long>(replayFrames_.size()),
                static_cast<unsigned long long>(replayBlockSnapshots_.size()),
                static_cast<unsigned long long>(replayEvents_.size()));
            if (frame)
            {
                const auto local = std::find_if(frame->actors.begin(), frame->actors.end(),
                    [](const ActorSample& actor) { return actor.local; });
                if (local != frame->actors.end())
                    ImGui::TextDisabled("Local: %s | %.1f, %.1f, %.1f | slot %d | item %d",
                        local->name.c_str(), local->position.x, local->position.y,
                        local->position.z, local->selectedSlot, local->heldItemId);
            }
            auto event = std::upper_bound(replayEvents_.begin(), replayEvents_.end(),
                playbackTimeUs_, [](int64_t time, const DataEvent& row)
                { return time < row.timeUs; });
            int shown = 0;
            while (event != replayEvents_.begin() && shown < 4)
            {
                --event;
                ImGui::TextDisabled("%.2fs  %s %s", event->timeUs / 1'000'000.0,
                    event->type.c_str(), event->label.c_str());
                ++shown;
            }
            if (!loadedReplayPath_.empty())
                ImGui::TextWrapped("%s", loadedReplayPath_.c_str());
            if (!loadedReplayStartedUtc_.empty())
                ImGui::TextDisabled("Recorded at %s", loadedReplayStartedUtc_.c_str());
        }
    }
}

nlohmann::json Replay::saveSettings() const
{
    return {{"mode", std::clamp(mode_, 0, 1)},
            {"data_sample_rate_hz", std::clamp(dataSampleRateHz_, 5, 60)},
            {"capture_blocks", captureBlocks_},
            {"show_replay_overlay", showPlaybackOverlay_},
            {"playback_speed", std::clamp(playbackSpeedIndex_, 0, 4)},
            {"video_fps", std::clamp(videoFps_, 15, 60)},
            {"video_bitrate_mbps", std::clamp(videoBitrateMbps_, 2, 40)},
            {"video_quality", std::clamp(videoQuality_, 0, 3)},
            {"capture_audio", captureAudio_}};
}

void Replay::loadSettings(const nlohmann::json& settings)
{
    if (settings.contains("mode"))
        mode_ = std::clamp(settings["mode"].get<int>(), 0, 1);
    if (settings.contains("data_sample_rate_hz"))
        dataSampleRateHz_ = std::clamp(settings["data_sample_rate_hz"].get<int>(), 5, 60);
    if (settings.contains("capture_blocks"))
        captureBlocks_ = settings["capture_blocks"].get<bool>();
    if (settings.contains("show_replay_overlay"))
        showPlaybackOverlay_ = settings["show_replay_overlay"].get<bool>();
    if (settings.contains("playback_speed"))
        playbackSpeedIndex_ = std::clamp(settings["playback_speed"].get<int>(), 0, 4);
    if (settings.contains("video_fps"))
        videoFps_ = std::clamp(settings["video_fps"].get<int>(), 15, 60);
    if (settings.contains("video_bitrate_mbps"))
        videoBitrateMbps_ = std::clamp(settings["video_bitrate_mbps"].get<int>(), 2, 40);
    if (settings.contains("video_quality"))
        videoQuality_ = std::clamp(settings["video_quality"].get<int>(), 0, 3);
    if (settings.contains("capture_audio"))
        captureAudio_ = settings["capture_audio"].get<bool>();
}

MC_REGISTER_MODULE(Replay);
}
