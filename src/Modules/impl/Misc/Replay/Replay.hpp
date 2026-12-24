#pragma once

#include "Modules/Module.hpp"
#include "Features/ECS/Events.hpp"

#include <chrono>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace mc
{
class Replay : public Module
{
public:
    Replay();
    void onFrame(float dt) override;
    void onRender() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& settings) override;

private:
    struct ActorSample
    {
        uint64_t runtimeId = 0;
        std::string name;
        Vec3 position{};
        Vec3 velocity{};
        float pitch = 0.0f;
        float yaw = 0.0f;
        float height = 1.8f;
        float health = -1.0f;
        int selectedSlot = -1;
        int heldItemId = -1;
        bool local = false;
        bool onGround = false;
        bool hurt = false;
        bool usingItem = false;
    };
    struct DataFrame
    {
        int64_t timeUs = 0;
        std::vector<ActorSample> actors;
    };
    struct DataBlock
    {
        int x = 0, y = 0, z = 0, id = 0;
    };
    struct BlockSnapshot
    {
        int64_t timeUs = 0;
        std::vector<DataBlock> blocks;
    };
    struct DataEvent
    {
        int64_t timeUs = 0;
        std::string type;
        std::string label;
        int x = 0, y = 0, z = 0, id = 0;
    };

    bool startRecording();
    void stopRecording();
    void writeDataFrame();
    void writeBlockSnapshot(int64_t timeUs);
    void writeDataEvent(const nlohmann::json& event);
    void onBlockPlaced(const ecs::BlockPlacedEvent& event);
    void onBlockBroken(const ecs::BlockBrokenEvent& event);
    void onPlayerJoined(const ecs::PlayerJoined& event);
    void onPlayerLeft(const ecs::PlayerLeft& event);
    void onHurt(const ecs::HurtEvent& event);
    std::string makeOutputPath(const char* extension) const;
    void refreshDataFiles();
    bool loadDataReplay(const std::string& path);
    void updatePlayback(float dt);
    void drawPlaybackOverlay();
    int64_t playbackDurationUs() const;
    const DataFrame* playbackFrame(int64_t timeUs) const;

    int mode_ = 0; // 0 = actor timeline, 1 = MP4 capture
    int dataSampleRateHz_ = 20;
    int playbackSpeedIndex_ = 2;
    int videoFps_ = 30;
    int videoBitrateMbps_ = 8;
    int videoQuality_ = 1;
    bool captureAudio_ = true;
    bool captureBlocks_ = true;
    bool playbackPlaying_ = false;
    bool showPlaybackOverlay_ = true;
    bool replayFilesScanned_ = false;
    bool dataRecording_ = false;
    bool priorBlocksEnabled_ = false;
    std::ofstream dataFile_;
    std::string outputPath_;
    std::string loadedReplayPath_;
    std::string loadedReplayStartedUtc_;
    std::string replayLoadError_;
    std::vector<std::string> replayFileNames_;
    std::vector<std::string> replayFilePaths_;
    std::vector<DataFrame> replayFrames_;
    std::vector<BlockSnapshot> replayBlockSnapshots_;
    std::vector<DataEvent> replayEvents_;
    int selectedReplayFile_ = -1;
    int64_t playbackTimeUs_ = 0;
    std::chrono::steady_clock::time_point startedAt_{};
    std::chrono::steady_clock::time_point lastDataFrame_{};
    std::chrono::steady_clock::time_point lastBlockSnapshot_{};
    uint64_t frameIndex_ = 0;
};
}
