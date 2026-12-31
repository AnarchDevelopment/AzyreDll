#include "CustomChat.hpp"
#include "ChatPresentation.hpp"

#include "Commands/CommandManager.hpp"
#include "Features/ChatSender.hpp"
#include "Framework/Math.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Widgets.hpp"
#include "Input/InputSystem.hpp"
#include "Modules/ModuleManager.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"
#include "Render/DX11.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/UI/Hooks/KeyGateHook.hpp"
#include "SDK/UI/Hooks/ChatOpenHook.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mc {
namespace {

constexpr ImU32 kPalette[16] = {
    IM_COL32(15, 15, 18, 255),    // 0 black (kept legible)
    IM_COL32(0, 55, 195, 255),    // 1 dark_blue
    IM_COL32(0, 170, 60, 255),    // 2 dark_green
    IM_COL32(0, 170, 170, 255),   // 3 dark_aqua
    IM_COL32(185, 35, 35, 255),   // 4 dark_red
    IM_COL32(170, 40, 170, 255),  // 5 dark_purple
    IM_COL32(255, 170, 0, 255),   // 6 gold
    IM_COL32(175, 180, 190, 255), // 7 gray
    IM_COL32(105, 112, 125, 255), // 8 dark_gray
    IM_COL32(95, 115, 255, 255),  // 9 blue
    IM_COL32(85, 245, 115, 255),  // a green
    IM_COL32(85, 245, 255, 255),  // b aqua
    IM_COL32(255, 90, 90, 255),   // c red
    IM_COL32(255, 95, 245, 255),  // d light_purple
    IM_COL32(255, 245, 95, 255),  // e yellow
    IM_COL32(246, 248, 252, 255), // f white
};

constexpr ImU32 kBaseText = IM_COL32(240, 243, 248, 255);
constexpr ImU32 kMuted = IM_COL32(150, 158, 172, 255);

constexpr float kMarginLeft = 12.0f;
constexpr float kMarginBottom = 12.0f;
constexpr float kCardRounding = 8.0f;
constexpr float kInputRounding = 8.0f;

std::string trimCopy(const std::string& text)
{
    size_t a = 0;
    while (a < text.size() && std::isspace(static_cast<unsigned char>(text[a])))
        ++a;
    size_t b = text.size();
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1])))
        --b;
    return text.substr(a, b - a);
}

std::string stripFormatting(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == 0xC2 && i + 2 < text.size() &&
            static_cast<unsigned char>(text[i + 1]) == 0xA7)
        {
            i += 2;
            continue;
        }
        if (c == 0xA7 && i + 1 < text.size() && (i == 0 || static_cast<unsigned char>(text[i - 1]) < 0x80))
        {
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string toLowerCopy(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string normalize(const std::string& text)
{
    return toLowerCopy(trimCopy(stripFormatting(text)));
}

bool sourceAlreadyInText(const std::string& source, const std::string& text)
{
    const std::string src = normalize(source);
    if (src.empty())
        return true;

    const std::string msg = normalize(text);
    if (msg.empty())
        return false;

    // Look in the opening segment so servers that already format ranks/names
    // like "[VIP] Steve: hi" or "<Steve> hi" do not receive a duplicate prefix.
    const size_t window = std::min(msg.size(), src.size() + 32);
    const size_t pos = msg.find(src);
    if (pos == std::string::npos || pos >= window)
        return false;

    const size_t endPos = pos + src.size();
    const bool leftBoundary = (pos == 0) || !std::isalnum(static_cast<unsigned char>(msg[pos - 1]));
    const bool rightBoundary = (endPos == msg.size()) || !std::isalnum(static_cast<unsigned char>(msg[endPos]));
    if (!leftBoundary || !rightBoundary)
        return false;

    // Confirm it looks like a sender prefix (e.g. "Steve:", "<Steve>", "Steve ")
    if (pos == 0)
        return true;
    const char prev = msg[pos - 1];
    const char next = endPos < msg.size() ? msg[endPos] : '\0';
    return prev == '<' || prev == '[' || prev == ' ' || next == '>' || next == ':' || next == ']';
}

template <class RunT>
void appendFormattedRuns(std::vector<RunT>& out, const std::string& text, ImU32 defaultColor)
{
    ImU32 color = defaultColor;
    bool bold = false;
    std::string chunk;

    auto flush = [&]() {
        if (!chunk.empty())
        {
            out.push_back(RunT{chunk, static_cast<uint32_t>(color), bold});
            chunk.clear();
        }
    };

    for (size_t i = 0; i < text.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(text[i]);
        char code = 0;
        if (c == 0xC2 && i + 2 < text.size() &&
            static_cast<unsigned char>(text[i + 1]) == 0xA7)
        {
            code = text[i + 2];
            i += 2;
        }
        else if (c == 0xA7 && i + 1 < text.size() && (i == 0 || static_cast<unsigned char>(text[i - 1]) < 0x80))
        {
            code = text[++i];
        }

        if (code)
        {
            flush();
            code = static_cast<char>(std::tolower(static_cast<unsigned char>(code)));
            if (code >= '0' && code <= '9')
                color = kPalette[code - '0'];
            else if (code >= 'a' && code <= 'f')
                color = kPalette[10 + (code - 'a')];
            else if (code == 'l')
                bold = true;
            else if (code == 'r')
            {
                color = defaultColor;
                bold = false;
            }
            continue;
        }
        chunk.push_back(static_cast<char>(c));
    }
    flush();
}

struct ChatFonts
{
    ImFont* regular;
    ImFont* bold;
};

ChatFonts chatFonts(int index)
{
    ImFont* regular = index == 1 ? dx11::chatMojangles(false) : dx11::riseFont();
    ImFont* bold = index == 1 ? dx11::chatMojangles(true) : dx11::hudFont();
    if (!regular)
        regular = ImGui::GetFont();
    return {regular, bold ? bold : regular};
}

float chatTextSize(int index, float size)
{
    // Mojangles TTF has a 12-unit line box for the game's 8-texel cell.
    return index == 1 && dx11::nativeFont(false) ? std::ceil(size * 8.f / 12.f) : size;
}

void setChatSampling(ImDrawList* draw, int index, bool nearest)
{
    const auto& io = ImGui::GetPlatformIO();
    if (index == 1 && io.DrawCallback_SetSamplerNearest && io.DrawCallback_SetSamplerLinear)
        draw->AddCallback(nearest ? io.DrawCallback_SetSamplerNearest : io.DrawCallback_SetSamplerLinear, nullptr);
}

float pixelOffset(float size)
{
    return std::max(1.f, std::round(size / 8.f));
}

ImU32 minecraftShadow(ImU32 color)
{
    // Quarter each RGB channel independently, retaining the text fade.
    return (color & IM_COL32_A_MASK) | ((color & 0x00FCFCFCu) >> 2);
}

float measureRun(ImFont* regular, ImFont* bold, float size, const std::string& text, bool isBold)
{
    ImFont* font = (isBold && bold) ? bold : regular;
    if (!font)
        font = ImGui::GetFont();
    if (!font || text.empty())
        return 0.0f;
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
}

bool cursorCurrentlyVisible()
{
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci))
        return false;
    return (ci.flags & CURSOR_SHOWING) != 0;
}

// Fade the shadow outwards.
void drawSoftBlackGlow(ImDrawList* draw, const ImVec2& min, const ImVec2& max,
                       float rounding, float alpha, float strength = 26.0f, float spread = 16.0f)
{
    if (!draw || max.y <= min.y || alpha <= 0.004f || strength <= 0.0f || spread <= 0.0f)
        return;

    constexpr int kLayers = 14;
    for (int i = 0; i < kLayers; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(kLayers - 1);
        const float pad = spread * t;
        const float inv = 1.0f - t;
        const float falloff = inv * inv * inv;
        const int a = static_cast<int>(strength * falloff * alpha);
        if (a <= 0)
            continue;
        draw->AddRectFilled(
            ImVec2(min.x - pad, min.y - pad),
            ImVec2(max.x + pad, max.y + pad),
            IM_COL32(0, 0, 0, a),
            rounding + pad);
    }
}

void drawGlassCard(ImDrawList* draw, const ImVec2& min, const ImVec2& max, float rounding,
                   float alpha, float displayW, float displayH, bool useBlur, bool useGlow)
{
    if (!draw || alpha <= 0.004f || max.x <= min.x || max.y <= min.y)
        return;

    if (useGlow)
        drawSoftBlackGlow(draw, min, max, rounding, alpha, 28.0f, 17.0f);

    bool drewBlur = false;
    if (useBlur && displayW > 1.0f && displayH > 1.0f)
    {
        blur::requestFullRate();
        if (void* srv = (blur::ready()) ? blur::srv() : nullptr)
        {
            const ImVec2 uv0(min.x / displayW, min.y / displayH);
            const ImVec2 uv1(max.x / displayW, max.y / displayH);
            draw->AddImageRounded(
                ImTextureRef(srv), min, max, uv0, uv1,
                IM_COL32(255, 255, 255, static_cast<int>(255.0f * alpha)),
                rounding);
            drewBlur = true;
        }
    }

    draw->AddRectFilled(min, max, IM_COL32(12, 12, 14,
        static_cast<int>((drewBlur ? 126.f : 156.f) * alpha)), rounding);
}

} // namespace

CustomChat::CustomChat()
    : Module("Custom Chat", "Rise-style chat with scrollable history and command input", Category::Interface, 0)
{
    markHasSettings();
}

void CustomChat::openPanel()
{
    open_ = true;
    caretX_ = stripTime_ = 0.f;
    panelHeightAnim_ = hudHeightAnim_;
    focusPending_ = true;
    scrollTarget_ = 0.0f;
    scrollDisplay_ = 0.0f;
    sentCursor_ = -1;
    sentDraft_.clear();
    input_[0] = '\0';
    keygate::setArmed(true);
    input::refreshUiCapture();
}

void CustomChat::closePanel()
{
    if (!open_)
    {
        keygate::setArmed(false);
        return;
    }
    open_ = false;
    hudHeightAnim_ = panelHeightAnim_;
    hudBgAlpha_ = 1.f;
    stripTime_ = 0.f;
    focusPending_ = false;
    sentCursor_ = -1;
    sentDraft_.clear();
    input_[0] = '\0';
    keygate::setArmed(false);
    input::refreshUiCapture();
}

void CustomChat::sendCurrent()
{
    const std::string text = trimCopy(std::string(input_));
    if (text.empty())
    {
        closePanel();
        return;
    }

    if (sentHistory_.empty() || sentHistory_.back() != text)
    {
        sentHistory_.push_back(text);
        while (sentHistory_.size() > 64)
            sentHistory_.pop_front();
    }

    if (commands::isCommand(text))
    {
        ModuleManager::get().queueCommand(text);
        closePanel();
        return;
    }

    if (text.front() == '/')
    {
        chatsend::sendCommand(text);
        closePanel();
        return;
    }

    if (!chatsend::send(text))
    {
        focusPending_ = true;
        return;
    }
    closePanel();
}

float CustomChat::arrivalOffset() const
{
    if (!animations_ || !incomingLines_)
        return 0.f;
    return incomingLines_ * chatui::arrival(static_cast<float>(ImGui::GetTime() - arrivalTime_));
}

void CustomChat::addMessage(const std::string& source, const std::string& text)
{
    const std::string plain = normalize(text);
    if (plain.empty())
        return;

    const double now = ImGui::GetTime();
    if (stackDuplicates_ && !history_.empty())
    {
        Entry& previous = history_.back();
        if (previous.source == source && previous.normalized == plain &&
            (now - previous.time) < 60.0)
        {
            ++previous.repeat;
            previous.time = now;
            previous.layoutRepeat = 0;
            const auto oldLines = static_cast<int>(previous.lines.size());
            layoutEntry(previous, std::min(width_, std::max(80.f, ImGui::GetIO().DisplaySize.x -
                kMarginLeft * 2)) - 18.f);
            const auto newLines = static_cast<int>(previous.lines.size());
            visibleLines_ = std::max(newLines, visibleLines_ + newLines - oldLines);
            nextHide_ = now + disappearMs_ / 1000.0;
            return;
        }
    }

    Entry entry;
    entry.source = source;
    entry.normalized = plain;
    entry.time = now;

    if (!source.empty() && !sourceAlreadyInText(source, text))
    {
        entry.runs.push_back(Run{"<", static_cast<uint32_t>(kBaseText), false});
        appendFormattedRuns(entry.runs, source, kBaseText);
        entry.runs.push_back(Run{"> ", static_cast<uint32_t>(kBaseText), false});
    }
    appendFormattedRuns(entry.runs, text, kBaseText);

    if (entry.runs.empty())
        return;

    const float width = std::min(width_, std::max(80.f, ImGui::GetIO().DisplaySize.x - kMarginLeft * 2));
    layoutEntry(entry, width - 18.f);
    const int added = static_cast<int>(entry.lines.size());
    const int cap = std::max(1, static_cast<int>(closedHeight_ / (fontSize_ + 3.f)));
    visibleLines_ = std::min(cap, visibleLines_ + added);
    nextHide_ = now + disappearMs_ / 1000.0;
    if (open_ && scrollTarget_ > 0.f)
    {
        scrollDisplay_ += added;
        scrollTarget_ += added;
    }
    else
    {
        // Rebase on the current visual offset when messages arrive in a burst.
        incomingLines_ = animations_ ? std::min(arrivalOffset() + added,
            (open_ ? panelHeight_ : closedHeight_) / (fontSize_ + 3.f)) : 0.f;
        arrivalTime_ = now;
    }
    history_.push_back(std::move(entry));
    while (static_cast<int>(history_.size()) > historySize_)
        history_.pop_front();
}

void CustomChat::drainList(uintptr_t helper, uintptr_t offset, bool fromHudList)
{
    const uintptr_t vector = helper + offset;
    uintptr_t begin = 0;
    uintptr_t end = 0;
    if (!mem::rawRead(&begin, vector, sizeof(begin)) ||
        !mem::rawRead(&end, vector + sizeof(uintptr_t), sizeof(end)) ||
        !begin || end <= begin)
        return;

    const size_t stride = off::chat::MessageSize;
    const size_t bytes = static_cast<size_t>(end - begin);
    if (!stride || (bytes % stride) != 0 || bytes > 0x8000)
        return;

    const size_t count = std::min<size_t>(bytes / stride, 64);
    chatui::visitRows(count, fromHudList, [&](size_t i)
    {
        const uintptr_t row = begin + i * stride;
        const std::string source = mem::readString(row + off::chat::MsgSourceName);
        const std::string text = mem::readString(row + off::chat::MsgVariant);
        if (!text.empty())
            addMessage(source, text);
    });

    // Clear only the logical end pointer so the game keeps its allocation and
    // vanilla HUD/scrollback stays empty.
    mem::rawWrite(vector + sizeof(uintptr_t), &begin, sizeof(begin));
}

void CustomChat::drainChat()
{
    if (!Game::get().localFound())
        return;

    Client client = Game::get().client();
    if (!client.valid())
        return;

    const uintptr_t helper = client.chatAddr();
    if (!helper || !mem::isReadable(helper, off::chain::ChatHudMessages + 0x10))
        return;

    drainList(helper, off::chain::ChatMessages, false);
    drainList(helper, off::chain::ChatHudMessages, true);
}

void CustomChat::layoutEntry(Entry& entry, float width)
{
    width = std::max(32.0f, width);
    if (entry.layoutWidth == width && entry.layoutFont == fontIndex_ &&
        entry.layoutFontSize == fontSize_ &&
        entry.layoutRepeat == entry.repeat && !entry.lines.empty())
        return;

    const auto [regular, bold] = chatFonts(fontIndex_);
    const float size = chatTextSize(fontIndex_, fontSize_);

    std::vector<Run> runs = entry.runs;
    if (entry.repeat > 1)
    {
        char suffix[24];
        std::snprintf(suffix, sizeof(suffix), " x%d", entry.repeat);
        runs.push_back(Run{suffix, static_cast<uint32_t>(kMuted), false});
    }

    entry.lines.clear();
    std::vector<Run> line;
    float lineWidth = 0.0f;

    for (const Run& run : runs)
    {
        size_t start = 0;
        while (start < run.text.size())
        {
            const size_t stopRaw = run.text.find(' ', start);
            const size_t stop = (stopRaw == std::string::npos) ? run.text.size() : stopRaw + 1;
            const std::string piece = run.text.substr(start, stop - start);
            const float pieceWidth = measureRun(regular, bold, size, piece, run.bold);
            const bool isSpace = !piece.empty() && piece.front() == ' ';

            if (!isSpace && lineWidth > 0.0f && lineWidth + pieceWidth > width)
            {
                entry.lines.push_back(std::move(line));
                line.clear();
                lineWidth = 0.0f;
            }
            if (!(isSpace && line.empty()))
            {
                line.push_back(Run{piece, run.color, run.bold});
                lineWidth += pieceWidth;
            }
            start = stop;
        }
    }

    if (!line.empty() || entry.lines.empty())
        entry.lines.push_back(std::move(line));

    entry.layoutWidth = width;
    entry.layoutFont = fontIndex_;
    entry.layoutFontSize = fontSize_;
    entry.layoutRepeat = entry.repeat;
}

void CustomChat::drawRuns(ImDrawList* draw, ImVec2 pos,
                          const std::vector<Run>& runs, float alpha)
{
    if (!draw || alpha <= 0.004f)
        return;

    const auto [regular, bold] = chatFonts(fontIndex_);
    const float size = chatTextSize(fontIndex_, fontSize_);

    const float clampedAlpha = clampf(alpha, 0.0f, 1.0f);
    const float shift = pixelOffset(size);
    const float y = std::round(pos.y + (fontSize_ - size) * 0.5f);
    // Lay down the entire shadow before any foreground, including the
    // generated angle brackets and adjacent server-formatted name segments.
    auto drawLine = [&](bool shadow) {
        float x = pos.x;
        const float offset = shadow ? shift : 0.f;
        for (const Run& run : runs)
        {
            if (run.text.empty())
                continue;
            ImFont* font = (run.bold && bold) ? bold : regular;
            if (!font)
                continue;
            const auto a = static_cast<ImU32>(((run.color >> IM_COL32_A_SHIFT) & 0xFF) * clampedAlpha);
            ImU32 color = (run.color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
            if (shadow)
                color = fontIndex_ == 1 ? minecraftShadow(color)
                                        : IM_COL32(0, 0, 0, static_cast<int>(175.f * clampedAlpha));
            draw->AddText(font, size, ImVec2(std::round(x) + offset, y + offset), color,
                          run.text.c_str(), run.text.c_str() + run.text.size());
            x += measureRun(regular, bold, size, run.text, run.bold);
        }
    };
    if (shadow_)
        drawLine(true);
    drawLine(false);
}

int CustomChat::inputCallbackStub(ImGuiInputTextCallbackData* data)
{
    if (!data || !data->UserData)
        return 0;
    return static_cast<CustomChat*>(data->UserData)->handleInputCallback(data);
}

int CustomChat::handleInputCallback(ImGuiInputTextCallbackData* data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways && focusPending_)
    {
        data->SelectionStart = data->SelectionEnd = data->CursorPos = data->BufTextLen;
        focusPending_ = false;
        return 0;
    }
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
    {
        const ImWchar c = data->EventChar;
        return (c == 0 || c == 0xA7 || c == 0x7F || (c < 0x20 && c != '\t')) ? 1 : 0;
    }

    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
    {
        if (sentHistory_.empty())
            return 0;

        const int prevCursor = sentCursor_;
        if (data->EventKey == ImGuiKey_UpArrow)
        {
            if (sentCursor_ == -1)
            {
                sentDraft_ = std::string(data->Buf, static_cast<size_t>(data->BufTextLen));
                sentCursor_ = static_cast<int>(sentHistory_.size()) - 1;
            }
            else if (sentCursor_ > 0)
            {
                --sentCursor_;
            }
        }
        else if (data->EventKey == ImGuiKey_DownArrow)
        {
            if (sentCursor_ != -1)
            {
                if (sentCursor_ + 1 < static_cast<int>(sentHistory_.size()))
                    ++sentCursor_;
                else
                    sentCursor_ = -1;
            }
        }

        if (prevCursor != sentCursor_)
        {
            const std::string& replacement =
                (sentCursor_ >= 0) ? sentHistory_[static_cast<size_t>(sentCursor_)] : sentDraft_;
            data->DeleteChars(0, data->BufTextLen);
            data->InsertChars(0, replacement.c_str());
        }
    }

    return 0;
}

void CustomChat::drawPanel(float openProgress, bool interactive)
{
    ImGuiIO& io = ImGui::GetIO();
    const float alpha = clampf(openProgress, 0.f, 1.f);
    const float padX = 9.f, padY = 6.f, gap = 6.f;
    const float width = std::min(width_, std::max(80.f, io.DisplaySize.x - kMarginLeft * 2));
    const float contentWidth = width - padX * 2.f;
    const float lineHeight = fontSize_ + 3.f;
    const float inputHeight = fontSize_ + 12.f;
    std::vector<DisplayLine> lines;
    lines.reserve(history_.size());
    for (auto& entry : history_)
    {
        layoutEntry(entry, contentWidth);
        for (const auto& line : entry.lines)
            lines.push_back({&line, 1.f});
    }
    const int total = static_cast<int>(lines.size());
    const float available = std::max(lineHeight, std::min(panelHeight_,
        io.DisplaySize.y - kMarginBottom * 2 - inputHeight - gap) - padY * 2);
    const int visibleCap = std::max(1, static_cast<int>(available / lineHeight));
    const float maxScroll = static_cast<float>(std::max(0, total - visibleCap));
    const float target = total ? std::min(total, visibleCap) * lineHeight + padY * 2 : 0.f;
    panelHeightAnim_ += (target - panelHeightAnim_) *
        (animations_ ? 1.f - std::exp(-14.f * io.DeltaTime) : 1.f);
    const float historyBoxH = interactive ? std::clamp(panelHeightAnim_, 0.f, target) : 0.f;
    const float totalHeight = historyBoxH + gap + inputHeight;
    const ImVec2 winPos(kMarginLeft, io.DisplaySize.y - kMarginBottom - totalHeight);
    if (interactive)
    {
        scrollTarget_ += io.MouseWheel * 3.f;
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) scrollTarget_ += visibleCap;
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) scrollTarget_ -= visibleCap;
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) scrollTarget_ = maxScroll;
        if (ImGui::IsKeyPressed(ImGuiKey_End)) scrollTarget_ = 0.f;
    }
    scrollTarget_ = std::clamp(scrollTarget_, 0.f, maxScroll);
    scrollDisplay_ = animations_ ? std::clamp(scrollDisplay_, 0.f, maxScroll) : scrollTarget_;

    ImGui::SetNextWindowPos(winPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, totalHeight), ImGuiCond_Always);
    if (focusPending_)
        ImGui::SetNextWindowFocus();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));

    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoBackground;

    if (ImGui::Begin("##custom_chat_panel", nullptr, flags | (interactive ? 0 : ImGuiWindowFlags_NoInputs)))
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();

        const ImVec2 histMin = winPos;
        const ImVec2 histMax(winPos.x + width, winPos.y + historyBoxH);

        const float inputY = histMax.y + gap;
        // Rise opens the input strip around its own centre.
        const float scale = animations_ ? chatui::stripScale(stripTime_, interactive) : 1.f;
        const ImVec2 inMin(winPos.x, inputY);
        const ImVec2 inMax(winPos.x + width, inputY + inputHeight);

        // Let the rounded card and its shadow extend past the window clip.
        draw->PushClipRectFullScreen();
        if (background_)
            drawGlassCard(draw, histMin, histMax, kCardRounding, 1.f,
                          io.DisplaySize.x, io.DisplaySize.y, true, glow_);
        else if (glow_)
            drawSoftBlackGlow(draw, histMin, histMax, kCardRounding, 1.f);
        draw->PopClipRect();

        if (historyBoxH > padY * 2)
        {
            const float contentTop = histMin.y + padY;
            const float contentBottom = histMax.y - padY;
            const float bottomIndex = static_cast<float>(total) - scrollDisplay_ - arrivalOffset();
            const int drawEnd = std::min(total, static_cast<int>(std::ceil(bottomIndex)) + 1);
            const int drawStart = std::max(0, static_cast<int>(std::floor(bottomIndex - static_cast<float>(visibleCap))) - 1);

            draw->PushClipRect(
                ImVec2(histMin.x + padX - 2.0f, contentTop - 2.0f),
                ImVec2(histMax.x - padX + 2.0f, contentBottom + 2.0f),
                true);

            setChatSampling(draw, fontIndex_, true);
            for (int i = drawStart; i < drawEnd; ++i)
            {
                const float distFromBottom = bottomIndex - static_cast<float>(i);
                const float y = contentBottom - distFromBottom * lineHeight;
                if (y + lineHeight < contentTop - 2.0f || y > contentBottom + 2.0f)
                    continue;
                const DisplayLine& dl = lines[static_cast<size_t>(i)];
                drawRuns(draw, ImVec2(histMin.x + padX, y), *dl.runs, dl.alpha);
            }

            setChatSampling(draw, fontIndex_, false);
            draw->PopClipRect();

            // Subtle scrollbar indicator only when scrolled or overflowing
            if (maxScroll > 0.0f && total > visibleCap)
            {
                const float trackH = contentBottom - contentTop;
                const float thumbRatio = clampf(static_cast<float>(visibleCap) / static_cast<float>(total), 0.12f, 1.0f);
                const float thumbH = std::max(16.0f, trackH * thumbRatio);
                if (interactive && trackH > thumbH)
                {
                    ImGui::SetCursorScreenPos(ImVec2(histMax.x - 10.f, contentTop));
                    ImGui::InvisibleButton("##history_scroll", ImVec2(10.f, trackH));
                    if (ImGui::IsItemActive())
                    {
                        const float t = (io.MousePos.y - contentTop - thumbH * 0.5f) / (trackH - thumbH);
                        scrollDisplay_ = scrollTarget_ = maxScroll * (1.f - std::clamp(t, 0.f, 1.f));
                    }
                }
                const float frac = maxScroll > 0.0f ? (1.0f - scrollDisplay_ / maxScroll) : 1.0f;
                const float thumbY = contentTop + (trackH - thumbH) * frac;
                draw->AddRectFilled(
                    ImVec2(histMax.x - 5.0f, thumbY),
                    ImVec2(histMax.x - 2.5f, thumbY + thumbH),
                    IM_COL32(255, 255, 255, static_cast<int>(55.0f * alpha)),
                    1.5f);
            }
        }

        // Scale just the input strip. Keep the edit state and hit testing
        // in normal coordinates so a bounce cannot cause horizontal scrolling.
        draw->PushClipRectFullScreen();
        const int stripStart = draw->VtxBuffer.Size;
        if (background_)
            drawGlassCard(draw, inMin, inMax, kInputRounding, alpha,
                          io.DisplaySize.x, io.DisplaySize.y, true, glow_);
        else if (glow_)
            drawSoftBlackGlow(draw, inMin, inMax, kInputRounding, alpha);
        if (interactive)
        {
            ImFont* font = chatFonts(fontIndex_).regular;
            const float size = chatTextSize(fontIndex_, fontSize_);
            const float textH = font ? font->CalcTextSizeA(size, FLT_MAX, 0.0f, "A").y : ImGui::GetTextLineHeight();
            const float inputTextY = inMin.y + std::floor((inputHeight - textH) * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(inMin.x + padX, inputTextY));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.96f, 0.99f, alpha));
            ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_InputTextCursor, IM_COL32(0, 0, 0, 0));
            if (font)
                ImGui::PushFont(font, size);
            if (focusPending_)
                ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(std::max(40.0f, contentWidth));
            setChatSampling(draw, fontIndex_, true);
            const bool pixelShadow = fontIndex_ == 1 && shadow_;
            ImDrawListSplitter layers;
            if (pixelShadow)
            {
                // Draw behind the edited text using this frame's buffer and scroll.
                layers.Split(draw, 2);
                layers.SetCurrentChannel(draw, 1);
            }
            const bool submitted = ImGui::InputText(
                "##custom_chat_input",
                input_,
                sizeof(input_),
                ImGuiInputTextFlags_EnterReturnsTrue |
                    ImGuiInputTextFlags_CallbackAlways |
                    ImGuiInputTextFlags_CallbackCharFilter |
                    ImGuiInputTextFlags_CallbackHistory,
                &CustomChat::inputCallbackStub,
                this);
            if (pixelShadow)
            {
                layers.SetCurrentChannel(draw, 0);
                const auto* state = ImGui::GetInputTextState(ImGui::GetItemID());
                const float scroll = state && ImGui::IsItemActive() ? state->Scroll.x : 0.f;
                const float shift = pixelOffset(ImGui::GetFontSize());
                const ImVec2 start = ImGui::GetItemRectMin();
                const ImVec2 end = ImGui::GetItemRectMax();
                draw->PushClipRect(start, ImVec2(end.x, end.y + shift), true);
                draw->AddText(font, ImGui::GetFontSize(), ImVec2(start.x - scroll + shift, start.y + shift),
                              minecraftShadow(ImGui::GetColorU32(ImGuiCol_Text)), input_);
                draw->PopClipRect();
                layers.Merge(draw);
            }
            setChatSampling(draw, fontIndex_, false);
            if (font)
                ImGui::PopFont();
            ImGui::PopStyleColor(4);
            ImGui::PopStyleVar(2);

            if (ImGui::IsItemActive())
            {
                // ImGui positions the IME one pixel before the actual cursor.
                // This already accounts for selection, UTF-8 and horizontal scroll.
                const float left = inMin.x + padX;
                const float target = std::clamp(GImGui->PlatformImeData.InputPos.x + 1.f - left,
                                                0.f, contentWidth);
                caretX_ = animations_ ? chatui::followCaret(caretX_, target, io.DeltaTime) : target;
                const float pulse = animations_ ? 0.5f + 0.5f * std::sin(float(ImGui::GetTime() / 0.15)) : 1.f;
                const float x = left + caretX_ - 1.f;
                draw->AddRectFilled(ImVec2(x, inputTextY), ImVec2(x + 1.6f, inputTextY + textH),
                    IM_COL32(255, 255, 255, int(255.f * alpha * pulse)));
            }
            if (submitted)
                sendCurrent();
            else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                closePanel();
            else if (!ImGui::IsItemActive() && !ImGui::IsMouseDown(0))
                focusPending_ = true;
        }
        if (scale != 1.f)
        {
            const ImVec2 center(inMin.x + width * 0.5f, inMin.y + inputHeight * 0.5f);
            for (int i = stripStart; i < draw->VtxBuffer.Size; ++i)
            {
                auto& p = draw->VtxBuffer[i].pos;
                p.x = center.x + (p.x - center.x) * scale;
                p.y = center.y + (p.y - center.y) * scale;
            }
        }
        draw->PopClipRect();
    }
    ImGui::End();

    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void CustomChat::drawHud()
{
    if (history_.empty())
        return;

    ImGuiIO& io = ImGui::GetIO();
    const float width = std::min(width_, std::max(80.f, io.DisplaySize.x - kMarginLeft * 2.f));
    const float padX = 9.0f;
    const float padY = 6.0f;
    const float contentWidth = width - padX * 2.0f;
    const float lineHeight = fontSize_ + 3.f;
    const int maxLines = std::max(1, static_cast<int>(std::floor(closedHeight_ / lineHeight)));
    // Include the outgoing top rows until the new ones finish scrolling in.
    const float offset = arrivalOffset();
    const int limit = std::min(maxLines, visibleLines_);
    // Never pull expired messages back in when the first new line arrives.
    const int required = limit == maxLines ? limit + static_cast<int>(std::ceil(offset)) : limit;
    std::vector<DisplayLine> activeLines;
    for (auto e = history_.rbegin(); e != history_.rend() &&
         static_cast<int>(activeLines.size()) < required; ++e)
    {
        layoutEntry(*e, contentWidth);
        for (auto l = e->lines.rbegin(); l != e->lines.rend() &&
             static_cast<int>(activeLines.size()) < required; ++l)
            activeLines.push_back({&*l, 1.f});
    }
    const int visibleCount = std::min(limit, static_cast<int>(activeLines.size()));
    const float targetH = visibleCount > 0
        ? static_cast<float>(visibleCount) * lineHeight + padY * 2.0f
        : 0.0f;
    const float targetAlpha = visibleCount ? 1.f : 0.f;
    if (animations_)
    {
        const float dt = std::max(0.0f, io.DeltaTime);
        const float k = 1.0f - std::exp(-dt * 14.0f);
        hudHeightAnim_ += (targetH - hudHeightAnim_) * k;
        hudBgAlpha_ += (targetAlpha - hudBgAlpha_) * k;
    }
    else
    {
        hudHeightAnim_ = targetH;
        hudBgAlpha_ = targetAlpha;
    }

    if (hudHeightAnim_ <= 2.0f || hudBgAlpha_ <= 0.004f)
        return;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float bottomY = io.DisplaySize.y - kMarginBottom - fontSize_ - 18.f;
    const ImVec2 boxMin(kMarginLeft, bottomY - hudHeightAnim_);
    const ImVec2 boxMax(kMarginLeft + width, bottomY);

    if (background_)
    {
        drawGlassCard(draw, boxMin, boxMax, kCardRounding, hudBgAlpha_,
                      io.DisplaySize.x, io.DisplaySize.y, true, glow_);
    }
    else if (glow_)
    {
        drawSoftBlackGlow(draw, boxMin, boxMax, kCardRounding, hudBgAlpha_, 20.0f, 13.0f);
    }

    if (visibleCount == 0 || hudHeightAnim_ < padY * 2.f)
        return;

    draw->PushClipRect(
        ImVec2(boxMin.x + padX - 2.0f, boxMin.y + padY - 2.0f),
        ImVec2(boxMax.x - padX + 2.0f, boxMax.y - padY + 2.0f),
        true);

    setChatSampling(draw, fontIndex_, true);
    for (size_t i = 0; i < activeLines.size(); ++i)
    {
        const float y = bottomY - padY - (static_cast<float>(i + 1) - offset) * lineHeight;
        drawRuns(draw, ImVec2(boxMin.x + padX, y), *activeLines[i].runs, hudBgAlpha_);
    }
    setChatSampling(draw, fontIndex_, false);
    draw->PopClipRect();
}

void CustomChat::onEnable()
{
    nativeRoute_ = chatopen::install();
    chatopen::setArmed(nativeRoute_ && Game::get().localFound());
    keygate::setArmed(false);
    keygate::setTBlockArmed(false);
    tWasDown_ = (GetAsyncKeyState('T') & 0x8000) != 0;
}

void CustomChat::onShutdown()
{
    onDisable();
    chatopen::uninstall();
}

void CustomChat::onDisable()
{
    chatopen::setArmed(false);
    closePanel();
    keygate::setTBlockArmed(false);
    keygate::setArmed(false);
    openAnim_ = 0.0f;
    hudHeightAnim_ = 0.0f;
    hudBgAlpha_ = 0.0f;
    visibleLines_ = 0;
    incomingLines_ = 0.f;
}

void CustomChat::onFrame(float dt)
{
    const bool hasLocalPlayer = Game::get().localFound();
    const bool gameScreen = !hasLocalPlayer || !input::windowActive() ||
                            menu::uiOwnsInput() || cursorCurrentlyVisible() ||
                            Game::get().client().chatOpen();

    chatopen::setArmed(nativeRoute_ && hasLocalPlayer);
    keygate::setTBlockArmed(!nativeRoute_ && !gameScreen);
    const auto request = chatopen::consume();
    if (request != chatopen::Request::None && !open_ &&
        hasLocalPlayer && input::windowActive() && !menu::uiOwnsInput())
    {
        openPanel();
        if (request == chatopen::Request::Command)
        {
            input_[0] = '/';
            input_[1] = 0;
        }
    }

    const bool tDown = (GetAsyncKeyState('T') & 0x8000) != 0;
    if (!nativeRoute_ && !gameScreen && tDown && !tWasDown_ && !open_)
        openPanel();
    tWasDown_ = tDown;

    if (open_ && (menu::visible() || menu::hudEditing() || !hasLocalPlayer ||
                  !input::windowActive() || Game::get().client().chatOpen()))
        closePanel();

    if (!Game::get().client().chatOpen())
        drainChat();

    if (disappearMs_ > 0 && visibleLines_ > 0 && ImGui::GetTime() >= nextHide_)
    {
        --visibleLines_;
        nextHide_ = ImGui::GetTime() + disappearMs_ / 1000.0;
    }
    stripTime_ += std::max(dt, 0.f);
    if (animations_)
    {
        openAnim_ = std::clamp(openAnim_ + (open_ ? dt : -dt) / 0.4f, 0.f, 1.f);
        scrollDisplay_ += (scrollTarget_ - scrollDisplay_) * (1.f - std::exp(-14.f * dt));
    }
    else
    {
        openAnim_ = open_ ? 1.f : 0.f;
        scrollDisplay_ = scrollTarget_;
        incomingLines_ = 0.f;
    }
}

void CustomChat::onRender()
{
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 1.0f || io.DisplaySize.y <= 1.0f)
        return;

    if (open_ || (animations_ && stripTime_ < 0.30f && openAnim_ > 0.f))
    {
        drawPanel(openAnim_, open_);
        if (open_)
            return;
    }

    if (!menu::visible() && !menu::hudEditing() && !Game::get().client().chatOpen())
        drawHud();
}

void CustomChat::drawSettings()
{
    static const char* const fontNames[] = {"Product Sans", "Mojangles"};
    widgets::CCombo("Font##customchat", &fontIndex_, fontNames, 2);
    widgets::CSlider("Font Size##customchat", &fontSize_, 11.0f, 26.0f, "%.0f");
    fontSize_ = std::round(fontSize_);
    widgets::CSlider("Width##customchat", &width_, 240.0f, 720.0f, "%.0f");
    widgets::CSlider("Panel Height##customchat", &panelHeight_, 140.0f, 420.0f, "%.0f");
    widgets::CSlider("Closed History##customchat", &closedHeight_, 40.0f, 320.0f, "%.0f");
    widgets::CSlider("History##customchat", &historySize_, 50, 1000, "%d");
    widgets::CSlider("Disappearance (ms)##customchat", &disappearMs_, 0, 10000, "%d");

    widgets::Checkbox("Animations##customchat", &animations_);
    widgets::Checkbox("Blur Background##customchat", &background_);
    widgets::Checkbox("Black Glow##customchat", &glow_);
    widgets::Checkbox("Text Shadow##customchat", &shadow_);
    widgets::Checkbox("Stack Duplicates##customchat", &stackDuplicates_);

    if (ImGui::Button("Clear History##customchat"))
    {
        history_.clear();
        visibleLines_ = 0;
        incomingLines_ = 0.f;
        hudHeightAnim_ = 0.0f;
        hudBgAlpha_ = 0.0f;
    }
}

nlohmann::json CustomChat::saveSettings() const
{
    return {
        {"font", fontIndex_},
        {"fontSize", fontSize_},
        {"width", width_},
        {"openHeight", panelHeight_},
        {"closedHeight", closedHeight_},
        {"historySize", historySize_},
        {"disappearMs", disappearMs_},
        {"animations", animations_},
        {"background", background_},
        {"glow", glow_},
        {"shadow", shadow_},
        {"stackDuplicates", stackDuplicates_}
    };
}

void CustomChat::loadSettings(const nlohmann::json& j)
{
    fontIndex_ = j.value("font", 0) == 1 ? 1 : 0;
    fontSize_ = j.value("fontSize", fontSize_);
    width_ = j.value("width", j.value("panelWidth", width_));
    panelHeight_ = j.value("openHeight", j.value("panelHeight", panelHeight_));
    closedHeight_ = j.value("closedHeight", closedHeight_);
    historySize_ = j.value("historySize", historySize_);
    disappearMs_ = j.value("disappearMs", disappearMs_);
    animations_ = j.value("animations", animations_);
    background_ = j.value("background", background_);
    glow_ = j.value("glow", glow_);
    shadow_ = j.value("shadow", shadow_);
    stackDuplicates_ = j.value("stackDuplicates", stackDuplicates_);
    fontSize_ = std::round(clampf(fontSize_, 11.0f, 26.0f));
    width_ = clampf(width_, 240.0f, 720.0f);
    panelHeight_ = clampf(panelHeight_, 140.0f, 420.0f);
    closedHeight_ = clampf(closedHeight_, 40.0f, 320.0f);
    historySize_ = std::clamp(historySize_, 50, 1000);
    disappearMs_ = std::clamp(disappearMs_, 0, 10000);
}

MC_REGISTER_MODULE(CustomChat);

} // namespace mc
