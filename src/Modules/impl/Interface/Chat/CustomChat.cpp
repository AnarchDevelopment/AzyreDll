#include "CustomChat.hpp"

#include "Commands/CommandManager.hpp"
#include "Features/ChatSender.hpp"
#include "Framework/ImRenderUtils.hpp"
#include "Framework/Math.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Theme.hpp"
#include "GUI/Widgets.hpp"
#include "Input/InputSystem.hpp"
#include "Modules/ModuleManager.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"
#include "Render/DX11.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/UI/Hooks/KeyGateHook.hpp"

#include <imgui.h>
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
constexpr ImU32 kPrefixBracket = IM_COL32(165, 173, 188, 255);
constexpr ImU32 kMuted = IM_COL32(150, 158, 172, 255);

constexpr float kMarginLeft = 16.0f;
constexpr float kMarginBottom = 26.0f;
constexpr float kCardRounding = 10.0f;
constexpr float kInputRounding = 9.0f;

float easeOutCubic(float t)
{
    t = clampf(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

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
        if (c == 0xA7 && i + 1 < text.size())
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
        else if (c == 0xA7 && i + 1 < text.size())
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

// Buttery-smooth 14-layer cubic black outer glow with zero visible banding.
void drawSoftBlackGlow(ImDrawList* draw, const ImVec2& min, const ImVec2& max,
                       float rounding, float alpha, float strength = 26.0f, float spread = 16.0f)
{
    if (!draw || alpha <= 0.004f || strength <= 0.0f || spread <= 0.0f)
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
                   float alpha, float displayW, float displayH, bool useBlur, bool useGlow,
                   bool highlightBorder = false)
{
    if (!draw || alpha <= 0.004f || max.x <= min.x || max.y <= min.y)
        return;

    if (useGlow)
        drawSoftBlackGlow(draw, min, max, rounding, alpha, 28.0f, 17.0f);

    bool drewBlur = false;
    if (useBlur && displayW > 1.0f && displayH > 1.0f)
    {
        blur::requestFullRate();
        if (void* srv = (blur::wanted() && blur::ready()) ? blur::srv() : nullptr)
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

    const ImVec4 rect(min.x, min.y, max.x, max.y);
    if (drewBlur)
    {
        renderutils::fillRoundedGradientRectangle(
            rect,
            IM_COL32(14, 17, 24, 255),
            IM_COL32(7, 9, 14, 255),
            rounding,
            0.50f * alpha,
            0.62f * alpha,
            0,
            draw);
    }
    else
    {
        renderutils::fillRoundedGradientRectangle(
            rect,
            IM_COL32(14, 17, 24, 255),
            IM_COL32(8, 10, 15, 255),
            rounding,
            0.84f * alpha,
            0.90f * alpha,
            0,
            draw);
    }

    if (highlightBorder)
    {
        const ImU32 border = theme::AccentAtU32(min.x, min.y, 0.55f * alpha);
        draw->AddRect(min, max, border, rounding, 0, 1.0f);
    }
    else
    {
        draw->AddRect(min, max,
                      IM_COL32(255, 255, 255, static_cast<int>(24.0f * alpha)),
                      rounding, 0, 1.0f);
    }
}

const char* keyName(int key)
{
    static char name[16];
    if (key == 0)
        return "None";
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
    {
        name[0] = static_cast<char>(key);
        name[1] = '\0';
        return name;
    }
    if (key >= VK_F1 && key <= VK_F12)
    {
        std::snprintf(name, sizeof(name), "F%d", key - VK_F1 + 1);
        return name;
    }
    if (key == VK_SPACE) return "Space";
    if (key == VK_RETURN) return "Enter";
    std::snprintf(name, sizeof(name), "0x%02X", key);
    return name;
}

} // namespace

CustomChat::CustomChat()
    : Module("Custom Chat", "Animated glassmorphic chat overlay", Category::Interface, 0)
{
    markHasSettings();
}

void CustomChat::openPanel()
{
    open_ = true;
    focusPending_ = true;
    scrollTarget_ = 0.0f;
    scrollDisplay_ = 0.0f;
    sentCursor_ = -1;
    sentDraft_.clear();
    input_[0] = '\0';
    keygate::setArmed(true);
}

void CustomChat::closePanel()
{
    if (!open_)
    {
        keygate::setArmed(false);
        return;
    }
    open_ = false;
    focusPending_ = false;
    sentCursor_ = -1;
    sentDraft_.clear();
    input_[0] = '\0';
    keygate::setArmed(false);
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

    chatsend::send(text);
    closePanel();
}

bool CustomChat::seenRecently(const std::string& key, double now) const
{
    for (const RecentKey& rk : recentKeys_)
    {
        if (rk.key == key && (now - rk.time) <= 0.30)
            return true;
    }
    return false;
}

void CustomChat::addMessage(const std::string& source, const std::string& text)
{
    const std::string plain = normalize(text);
    if (plain.empty())
        return;

    const std::string key = normalize(source) + "\x1f" + plain;
    if (std::find(frameSeen_.begin(), frameSeen_.end(), key) != frameSeen_.end())
        return;
    frameSeen_.push_back(key);

    const double now = ImGui::GetTime();
    while (!recentKeys_.empty() && (now - recentKeys_.front().time) > 0.35)
        recentKeys_.pop_front();

    if (stackDuplicates_ && !history_.empty())
    {
        Entry& previous = history_.back();
        if (previous.source == source && previous.normalized == plain &&
            (now - previous.time) < 60.0)
        {
            ++previous.repeat;
            previous.time = now;
            previous.layoutRepeat = 0;
            recentKeys_.push_back(RecentKey{key, now});
            return;
        }
    }

    Entry entry;
    entry.source = source;
    entry.normalized = plain;
    entry.time = now;
    entry.appear = animations_ ? 0.0f : 1.0f;

    if (!source.empty() && !sourceAlreadyInText(source, text))
    {
        entry.runs.push_back(Run{"<", static_cast<uint32_t>(kPrefixBracket), false});
        appendFormattedRuns(entry.runs, source, kBaseText);
        entry.runs.push_back(Run{"> ", static_cast<uint32_t>(kPrefixBracket), false});
    }
    appendFormattedRuns(entry.runs, text, kBaseText);

    if (entry.runs.empty())
        return;

    history_.push_back(std::move(entry));
    while (static_cast<int>(history_.size()) > historySize_)
        history_.pop_front();

    recentKeys_.push_back(RecentKey{key, now});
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
    const double now = ImGui::GetTime();

    // ChatHelper stores newest first; traverse in reverse for chronological order.
    for (size_t i = count; i-- > 0;)
    {
        const uintptr_t row = begin + i * stride;
        const std::string source = mem::readString(row + off::chat::MsgSourceName);
        const std::string text = mem::readString(row + off::chat::MsgText);
        if (text.empty())
            continue;

        if (fromHudList)
        {
            const std::string key = normalize(source) + "\x1f" + normalize(text);
            if (seenRecently(key, now))
                continue;
        }
        addMessage(source, text);
    }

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

    frameSeen_.clear();
    drainList(helper, off::chain::ChatMessages, false);
    drainList(helper, off::chain::ChatHudMessages, true);
}

void CustomChat::layoutEntry(Entry& entry, float width)
{
    width = std::max(32.0f, width);
    if (entry.layoutWidth == width && entry.layoutFontSize == fontSize_ &&
        entry.layoutRepeat == entry.repeat && !entry.lines.empty())
        return;

    ImFont* regular = dx11::gameFont();
    ImFont* bold = dx11::gameFontBold();
    if (!regular)
        regular = ImGui::GetFont();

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
            const float pieceWidth = measureRun(regular, bold, fontSize_, piece, run.bold);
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
    entry.layoutFontSize = fontSize_;
    entry.layoutRepeat = entry.repeat;
}

void CustomChat::drawRuns(ImDrawList* draw, ImVec2 pos,
                          const std::vector<Run>& runs, float alpha)
{
    if (!draw || alpha <= 0.004f)
        return;

    ImFont* regular = dx11::gameFont();
    ImFont* bold = dx11::gameFontBold();
    if (!regular)
        regular = ImGui::GetFont();

    const float clampedAlpha = clampf(alpha, 0.0f, 1.0f);
    float x = pos.x;

    for (const Run& run : runs)
    {
        if (run.text.empty())
            continue;
        ImFont* font = (run.bold && bold) ? bold : regular;
        if (!font)
            continue;

        ImU32 color = static_cast<ImU32>(run.color);
        const int a = static_cast<int>(((color >> IM_COL32_A_SHIFT) & 0xFF) * clampedAlpha);
        color = (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);

        if (shadow_)
        {
            draw->AddText(font, fontSize_, ImVec2(x + 1.0f, pos.y + 1.0f),
                          IM_COL32(0, 0, 0, static_cast<int>(175.0f * clampedAlpha)),
                          run.text.c_str(), run.text.c_str() + run.text.size());
        }
        draw->AddText(font, fontSize_, ImVec2(x, pos.y), color,
                      run.text.c_str(), run.text.c_str() + run.text.size());

        x += measureRun(regular, bold, fontSize_, run.text, run.bold);
    }
}

void CustomChat::handleHistoryKeys(float contentWidth, float contentHeight)
{
    size_t totalLines = 0;
    for (Entry& entry : history_)
    {
        layoutEntry(entry, contentWidth);
        totalLines += entry.lines.size();
    }

    const float lineHeight = fontSize_ + 5.0f;
    const int pageLines = std::max(1, static_cast<int>(contentHeight / lineHeight) - 1);
    const float maxScroll = static_cast<float>(std::max(0, static_cast<int>(totalLines) - pageLines));

    if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true))
        scrollTarget_ = std::min(maxScroll, scrollTarget_ + static_cast<float>(pageLines));
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true))
        scrollTarget_ = std::max(0.0f, scrollTarget_ - static_cast<float>(pageLines));
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false))
        scrollTarget_ = maxScroll;
    if (ImGui::IsKeyPressed(ImGuiKey_End, false))
        scrollTarget_ = 0.0f;

    scrollTarget_ = std::clamp(scrollTarget_, 0.0f, maxScroll);
}

int CustomChat::inputCallbackStub(ImGuiInputTextCallbackData* data)
{
    if (!data || !data->UserData)
        return 0;
    return static_cast<CustomChat*>(data->UserData)->handleInputCallback(data);
}

int CustomChat::handleInputCallback(ImGuiInputTextCallbackData* data)
{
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
    const float eased = animations_ ? easeOutCubic(openProgress) : 1.0f;
    const float alpha = animations_ ? clampf(openProgress, 0.0f, 1.0f) : 1.0f;
    const float slideY = animations_ ? (1.0f - eased) * 16.0f : 0.0f;

    const float width = std::min(width_, std::max(220.0f, io.DisplaySize.x - 32.0f));
    const float inputHeight = std::max(32.0f, fontSize_ + 15.0f);
    const float gap = 7.0f;
    const float historyBoxH = std::min(panelHeight_, std::max(100.0f, io.DisplaySize.y - inputHeight - gap - 44.0f));
    const float totalHeight = historyBoxH + gap + inputHeight;

    const ImVec2 winPos(kMarginLeft, io.DisplaySize.y - kMarginBottom - totalHeight + slideY);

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
        ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoMouseInputs |
        ImGuiWindowFlags_NoBackground;

    if (ImGui::Begin("##custom_chat_panel", nullptr, flags))
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float padX = 12.0f;
        const float padY = 10.0f;

        const ImVec2 histMin = winPos;
        const ImVec2 histMax(winPos.x + width, winPos.y + historyBoxH);

        const float inputY = histMax.y + gap;
        const ImVec2 inMin(winPos.x, inputY);
        const ImVec2 inMax(winPos.x + width, inputY + inputHeight);

        if (background_ || glow_)
        {
            if (background_)
            {
                drawGlassCard(draw, histMin, histMax, kCardRounding, alpha,
                              io.DisplaySize.x, io.DisplaySize.y, true, glow_, false);
                drawGlassCard(draw, inMin, inMax, kInputRounding, alpha,
                              io.DisplaySize.x, io.DisplaySize.y, true, glow_, true);
            }
            else if (glow_)
            {
                drawSoftBlackGlow(draw, histMin, histMax, kCardRounding, alpha, 24.0f, 15.0f);
                drawSoftBlackGlow(draw, inMin, inMax, kInputRounding, alpha, 24.0f, 15.0f);
            }
        }

        // Subtle left accent pill inside the input bar
        const float pillH = std::max(12.0f, inputHeight * 0.44f);
        const float pillY = inMin.y + (inputHeight - pillH) * 0.5f;
        draw->AddRectFilled(
            ImVec2(inMin.x + 8.0f, pillY),
            ImVec2(inMin.x + 10.5f, pillY + pillH),
            theme::AccentAtU32(inMin.x, pillY, alpha),
            1.5f);

        // Build wrapped display lines with smooth scroll & per-entry fade/slide
        const float contentWidth = width - padX * 2.0f;
        const float contentTop = histMin.y + padY;
        const float contentBottom = histMax.y - padY;
        const float lineHeight = fontSize_ + 5.0f;

        std::vector<DisplayLine> lines;
        lines.reserve(history_.size() * 2);
        for (Entry& entry : history_)
        {
            layoutEntry(entry, contentWidth);
            const float msgEase = animations_ ? easeOutCubic(entry.appear) : 1.0f;
            const float slideX = animations_ ? -(1.0f - msgEase) * 14.0f : 0.0f;
            const float msgAlpha = alpha * msgEase;
            for (const auto& l : entry.lines)
                lines.push_back(DisplayLine{&l, msgAlpha, slideX});
        }

        const int visibleCap = std::max(1, static_cast<int>((contentBottom - contentTop) / lineHeight));
        const float maxScroll = static_cast<float>(std::max(0, static_cast<int>(lines.size()) - visibleCap));
        scrollTarget_ = std::clamp(scrollTarget_, 0.0f, maxScroll);
        scrollDisplay_ = std::clamp(scrollDisplay_, 0.0f, maxScroll);

        const int total = static_cast<int>(lines.size());
        const float bottomIndex = static_cast<float>(total) - scrollDisplay_;
        const int drawEnd = std::min(total, static_cast<int>(std::ceil(bottomIndex)) + 1);
        const int drawStart = std::max(0, static_cast<int>(std::floor(bottomIndex - static_cast<float>(visibleCap))) - 1);

        draw->PushClipRect(
            ImVec2(histMin.x + padX - 2.0f, contentTop - 2.0f),
            ImVec2(histMax.x - padX + 2.0f, contentBottom + 2.0f),
            true);

        for (int i = drawStart; i < drawEnd; ++i)
        {
            const float distFromBottom = bottomIndex - static_cast<float>(i);
            const float y = contentBottom - distFromBottom * lineHeight;
            if (y + lineHeight < contentTop - 2.0f || y > contentBottom + 2.0f)
                continue;
            const DisplayLine& dl = lines[static_cast<size_t>(i)];
            drawRuns(draw, ImVec2(histMin.x + padX + dl.slideX, y), *dl.runs, dl.alpha);
        }

        draw->PopClipRect();

        // Subtle scrollbar indicator only when scrolled or overflowing
        if (maxScroll > 0.0f && total > visibleCap)
        {
            const float trackH = contentBottom - contentTop;
            const float thumbRatio = clampf(static_cast<float>(visibleCap) / static_cast<float>(total), 0.12f, 1.0f);
            const float thumbH = std::max(16.0f, trackH * thumbRatio);
            const float frac = maxScroll > 0.0f ? (1.0f - scrollDisplay_ / maxScroll) : 1.0f;
            const float thumbY = contentTop + (trackH - thumbH) * frac;
            draw->AddRectFilled(
                ImVec2(histMax.x - 5.0f, thumbY),
                ImVec2(histMax.x - 2.5f, thumbY + thumbH),
                IM_COL32(255, 255, 255, static_cast<int>(55.0f * alpha)),
                1.5f);
        }

        // Input box (only interactive while open so closing animation never holds WantTextInput)
        if (interactive)
        {
            ImFont* font = dx11::gameFont();
            const float textH = font ? font->CalcTextSizeA(fontSize_, FLT_MAX, 0.0f, "A").y : ImGui::GetTextLineHeight();
            const float inputTextY = inMin.y + std::floor((inputHeight - textH) * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(inMin.x + 18.0f, inputTextY));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.96f, 0.99f, alpha));
            if (font)
                ImGui::PushFont(font, fontSize_);
            if (focusPending_)
            {
                ImGui::SetKeyboardFocusHere();
                focusPending_ = false;
            }
            ImGui::SetNextItemWidth(std::max(40.0f, width - 30.0f));
            const bool submitted = ImGui::InputText(
                "##custom_chat_input",
                input_,
                sizeof(input_),
                ImGuiInputTextFlags_EnterReturnsTrue |
                    ImGuiInputTextFlags_CallbackCharFilter |
                    ImGuiInputTextFlags_CallbackHistory,
                &CustomChat::inputCallbackStub,
                this);
            if (font)
                ImGui::PopFont();
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(2);

            if (submitted)
                sendCurrent();
            else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                closePanel();
            else
                handleHistoryKeys(contentWidth, contentBottom - contentTop);
        }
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
    const float width = std::min(width_, std::max(180.0f, io.DisplaySize.x - kMarginLeft * 2.0f));
    const float padX = 11.0f;
    const float padY = 8.0f;
    const float contentWidth = width - padX * 2.0f;
    const float lineHeight = fontSize_ + 4.5f;
    const int maxLines = std::max(1, static_cast<int>(std::floor(closedHeight_ / lineHeight)));
    const double now = ImGui::GetTime();

    std::vector<DisplayLine> activeLines;
    activeLines.reserve(static_cast<size_t>(maxLines) + 4);

    for (Entry& entry : history_)
    {
        float lifeAlpha = 1.0f;
        if (disappearMs_ > 0)
        {
            const double ageMs = (now - entry.time) * 1000.0;
            if (ageMs >= disappearMs_ + 700.0)
                continue;
            if (ageMs > disappearMs_)
            {
                const float fadeT = static_cast<float>(ageMs - disappearMs_) / 700.0f;
                lifeAlpha = 1.0f - easeOutCubic(fadeT);
            }
        }

        const float msgEase = animations_ ? easeOutCubic(entry.appear) : 1.0f;
        const float lineAlpha = lifeAlpha * msgEase;
        if (lineAlpha <= 0.004f)
            continue;

        layoutEntry(entry, contentWidth);
        const float slideX = animations_ ? -(1.0f - msgEase) * 12.0f : 0.0f;
        for (const auto& l : entry.lines)
            activeLines.push_back(DisplayLine{&l, lineAlpha, slideX});
    }

    const size_t first = activeLines.size() > static_cast<size_t>(maxLines)
        ? activeLines.size() - static_cast<size_t>(maxLines)
        : 0;
    const size_t visibleCount = activeLines.size() - first;

    const float targetH = visibleCount > 0
        ? static_cast<float>(visibleCount) * lineHeight + padY * 2.0f
        : 0.0f;
    float maxLineAlpha = 0.0f;
    for (size_t i = first; i < activeLines.size(); ++i)
        maxLineAlpha = std::max(maxLineAlpha, activeLines[i].alpha);

    if (animations_)
    {
        const float dt = std::max(0.0f, io.DeltaTime);
        const float k = 1.0f - std::exp(-dt * 14.0f);
        if (hudHeightAnim_ <= 0.5f && targetH > 0.0f)
            hudHeightAnim_ = targetH;
        else
            hudHeightAnim_ += (targetH - hudHeightAnim_) * k;
        hudBgAlpha_ += (maxLineAlpha - hudBgAlpha_) * k;
    }
    else
    {
        hudHeightAnim_ = targetH;
        hudBgAlpha_ = maxLineAlpha;
    }

    if (hudHeightAnim_ <= 2.0f || hudBgAlpha_ <= 0.004f)
        return;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float bottomY = io.DisplaySize.y - kMarginBottom;
    const ImVec2 boxMin(kMarginLeft, bottomY - hudHeightAnim_);
    const ImVec2 boxMax(kMarginLeft + width, bottomY);

    if (background_)
    {
        drawGlassCard(draw, boxMin, boxMax, kCardRounding, hudBgAlpha_,
                      io.DisplaySize.x, io.DisplaySize.y, true, glow_, false);
    }
    else if (glow_)
    {
        drawSoftBlackGlow(draw, boxMin, boxMax, kCardRounding, hudBgAlpha_, 20.0f, 13.0f);
    }

    if (visibleCount == 0)
        return;

    draw->PushClipRect(
        ImVec2(boxMin.x + padX - 2.0f, boxMin.y + padY - 2.0f),
        ImVec2(boxMax.x - padX + 2.0f, boxMax.y - padY + 2.0f),
        true);

    const float linesTop = bottomY - padY - static_cast<float>(visibleCount) * lineHeight;
    for (size_t i = first; i < activeLines.size(); ++i)
    {
        const float y = linesTop + static_cast<float>(i - first) * lineHeight;
        const DisplayLine& dl = activeLines[i];
        drawRuns(draw, ImVec2(boxMin.x + padX + dl.slideX, y), *dl.runs, dl.alpha);
    }

    draw->PopClipRect();
}

void CustomChat::onEnable()
{
    keygate::install();
    keygate::setArmed(false);
    keygate::setTBlockArmed(false);
    tWasDown_ = (GetAsyncKeyState('T') & 0x8000) != 0;
    openKeyWasDown_ = (openKey_ > 0 && openKey_ < 256)
        ? ((GetAsyncKeyState(openKey_) & 0x8000) != 0)
        : false;
}

void CustomChat::onDisable()
{
    closePanel();
    keygate::setTBlockArmed(false);
    keygate::setArmed(false);
    openAnim_ = 0.0f;
    hudHeightAnim_ = 0.0f;
    hudBgAlpha_ = 0.0f;
    recentKeys_.clear();
    frameSeen_.clear();
}

void CustomChat::onFrame(float dt)
{
    const bool hasLocalPlayer = Game::get().localFound();
    const bool gameScreen = !hasLocalPlayer || !input::windowActive() ||
                            menu::visible() || cursorCurrentlyVisible() ||
                            Game::get().client().chatOpen();

    keygate::setTBlockArmed(!gameScreen);

    const bool tDown = (GetAsyncKeyState('T') & 0x8000) != 0;
    if (!gameScreen && tDown && !tWasDown_ && !open_ && !pickKey_)
        openPanel();
    tWasDown_ = tDown;

    if (openKey_ > 0 && openKey_ < 256 && openKey_ != 'T')
    {
        const bool down = (GetAsyncKeyState(openKey_) & 0x8000) != 0;
        if (!gameScreen && down && !openKeyWasDown_ && !open_ && !pickKey_)
            openPanel();
        openKeyWasDown_ = down;
    }

    if (open_ && (menu::visible() || !hasLocalPlayer))
        closePanel();

    drainChat();

    const float step = 1.0f - std::exp(-std::max(0.0f, dt) * 14.0f);
    const float targetOpen = open_ ? 1.0f : 0.0f;

    if (animations_)
    {
        openAnim_ += (targetOpen - openAnim_) * step;
        scrollDisplay_ += (scrollTarget_ - scrollDisplay_) * step;
        for (Entry& entry : history_)
        {
            if (entry.appear < 1.0f)
                entry.appear = std::min(1.0f, entry.appear + (1.0f - entry.appear) * step + dt * 2.5f);
        }
    }
    else
    {
        openAnim_ = targetOpen;
        scrollDisplay_ = scrollTarget_;
        for (Entry& entry : history_)
            entry.appear = 1.0f;
    }
}

void CustomChat::onRender()
{
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 1.0f || io.DisplaySize.y <= 1.0f)
        return;

    if (open_ || openAnim_ > 0.01f)
    {
        drawPanel(openAnim_, open_);
        return;
    }

    if (!menu::visible() && !menu::hudEditing() && !Game::get().client().chatOpen())
        drawHud();
}

void CustomChat::drawSettings()
{
    widgets::CSlider("Font Size##customchat", &fontSize_, 11.0f, 26.0f, "%.0f");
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

    ImGui::Text("Open Key: %s", keyName(openKey_));
    ImGui::SameLine();
    if (ImGui::Button(pickKey_ ? "Press a key...##customchat" : "Set##customchat"))
        pickKey_ = true;
    if (pickKey_)
    {
        for (int key = 1; key < 256; ++key)
        {
            if (key == VK_LBUTTON || key == VK_RBUTTON || key == VK_MBUTTON || key == VK_INSERT)
                continue;
            if (GetAsyncKeyState(key) & 0x8000)
            {
                openKey_ = key == VK_ESCAPE ? 0 : key;
                pickKey_ = false;
                break;
            }
        }
    }

    if (ImGui::Button("Clear History##customchat"))
    {
        history_.clear();
        recentKeys_.clear();
        frameSeen_.clear();
        hudHeightAnim_ = 0.0f;
        hudBgAlpha_ = 0.0f;
    }
}

nlohmann::json CustomChat::saveSettings() const
{
    return {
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
        {"stackDuplicates", stackDuplicates_},
        {"openKey", openKey_},
        {"openKeyVersion", 5}
    };
}

void CustomChat::loadSettings(const nlohmann::json& j)
{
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
    openKey_ = j.value("openKey", openKey_);
    if (j.value("openKeyVersion", 0) < 3 && openKey_ == 'Y')
        openKey_ = 'T';

    fontSize_ = clampf(fontSize_, 11.0f, 26.0f);
    width_ = clampf(width_, 240.0f, 720.0f);
    panelHeight_ = clampf(panelHeight_, 140.0f, 420.0f);
    closedHeight_ = clampf(closedHeight_, 40.0f, 320.0f);
    historySize_ = std::clamp(historySize_, 50, 1000);
    disappearMs_ = std::clamp(disappearMs_, 0, 10000);
    openKey_ = (openKey_ > 0 && openKey_ < 256) ? openKey_ : 0;
}

MC_REGISTER_MODULE(CustomChat);

} // namespace mc
