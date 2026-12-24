#pragma once

#include "Modules/Module.hpp"

#include <imgui.h>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace mc {

// Keyboard-driven custom chat overlay with live blur, soft black glow,
// smooth animations and full Minecraft color code support.
// Mouse, cursor and wheel always remain owned by the game.
class CustomChat : public Module
{
public:
    CustomChat();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onRender() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

    bool capturesText() const override { return open_; }

private:
    struct Run
    {
        std::string text;
        uint32_t color = 0;
        bool bold = false;
    };

    struct Entry
    {
        std::string source;
        std::string normalized;
        std::vector<Run> runs;
        std::vector<std::vector<Run>> lines;
        int repeat = 1;
        double time = 0.0;
        float appear = 0.0f;
        float layoutWidth = -1.0f;
        float layoutFontSize = -1.0f;
        int layoutRepeat = 0;
    };

    struct DisplayLine
    {
        const std::vector<Run>* runs = nullptr;
        float alpha = 1.0f;
        float slideX = 0.0f;
    };

    struct RecentKey
    {
        std::string key;
        double time = 0.0;
    };

    void openPanel();
    void closePanel();
    void sendCurrent();

    void drainChat();
    void drainList(uintptr_t helper, uintptr_t offset, bool fromHudList);
    void addMessage(const std::string& source, const std::string& text);
    bool seenRecently(const std::string& key, double now) const;

    void layoutEntry(Entry& entry, float width);
    void drawRuns(ImDrawList* draw, ImVec2 pos, const std::vector<Run>& runs, float alpha);
    void drawPanel(float openProgress, bool interactive);
    void drawHud();
    void handleHistoryKeys(float contentWidth, float contentHeight);

    static int inputCallbackStub(ImGuiInputTextCallbackData* data);
    int handleInputCallback(ImGuiInputTextCallbackData* data);

    // ---- state ----
    bool open_ = false;
    bool focusPending_ = false;
    bool pickKey_ = false;
    bool tWasDown_ = false;
    bool openKeyWasDown_ = false;

    // ---- animations ----
    float openAnim_ = 0.0f;
    float scrollTarget_ = 0.0f;
    float scrollDisplay_ = 0.0f;
    float hudHeightAnim_ = 0.0f;
    float hudBgAlpha_ = 0.0f;

    // ---- input ----
    char input_[256]{};
    std::deque<std::string> sentHistory_;
    int sentCursor_ = -1;
    std::string sentDraft_;

    // ---- messages ----
    std::deque<Entry> history_;
    std::deque<RecentKey> recentKeys_;
    std::vector<std::string> frameSeen_;

    // ---- settings ----
    float fontSize_ = 16.0f;
    float width_ = 480.0f;
    float panelHeight_ = 240.0f;
    float closedHeight_ = 140.0f;
    int historySize_ = 400;
    int disappearMs_ = 5500;
    bool animations_ = true;
    bool background_ = true;
    bool glow_ = true;
    bool shadow_ = true;
    bool stackDuplicates_ = true;
    int openKey_ = 'T';
};

} // namespace mc
