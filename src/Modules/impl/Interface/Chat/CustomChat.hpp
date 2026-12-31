#pragma once

#include "Modules/Module.hpp"

#include <imgui.h>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace mc {

class CustomChat : public Module
{
public:
    CustomChat();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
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
        float layoutWidth = -1.0f;
        int layoutFont = -1;
        float layoutFontSize = -1.0f;
        int layoutRepeat = 0;
    };

    struct DisplayLine
    {
        const std::vector<Run>* runs = nullptr;
        float alpha = 1.0f;
    };

    void openPanel();
    void closePanel();
    void sendCurrent();

    void drainChat();
    void drainList(uintptr_t helper, uintptr_t offset, bool fromHudList);
    void addMessage(const std::string& source, const std::string& text);
    float arrivalOffset() const;

    void layoutEntry(Entry& entry, float width);
    void drawRuns(ImDrawList* draw, ImVec2 pos, const std::vector<Run>& runs, float alpha);
    void drawPanel(float openProgress, bool interactive);
    void drawHud();

    static int inputCallbackStub(ImGuiInputTextCallbackData* data);
    int handleInputCallback(ImGuiInputTextCallbackData* data);

    // ---- state ----
    bool open_ = false;
    bool focusPending_ = false;
    bool nativeRoute_ = false;
    bool tWasDown_ = false;

    // ---- animations ----
    float openAnim_ = 0.0f;
    float stripTime_ = 0.f;
    float caretX_ = 0.f;
    float incomingLines_ = 0.f;
    double arrivalTime_ = 0;
    double nextHide_ = 0;
    int visibleLines_ = 0;
    float scrollTarget_ = 0.0f;
    float scrollDisplay_ = 0.0f;
    float panelHeightAnim_ = 0.f;
    float hudHeightAnim_ = 0.0f;
    float hudBgAlpha_ = 0.0f;

    // ---- input ----
    char input_[256]{};
    std::deque<std::string> sentHistory_;
    int sentCursor_ = -1;
    std::string sentDraft_;

    // ---- messages ----
    std::deque<Entry> history_;

    // ---- settings ----
    int fontIndex_ = 0;
    float fontSize_ = 16.0f;
    float width_ = 480.0f;
    float panelHeight_ = 240.0f;
    float closedHeight_ = 140.0f;
    int historySize_ = 400;
    int disappearMs_ = 5000;
    bool animations_ = true;
    bool background_ = true;
    bool glow_ = true;
    bool shadow_ = true;
    bool stackDuplicates_ = true;
};

} // namespace mc
