#include "StartScreen.hpp"
#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Engine/VTable/VTables.hpp"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace mc::startscreen {
namespace {
// 0.15.10: the UI factory at 0xA97D0 builds each child definition, checks
// its ignored byte, then recurses. The input JSON belongs to the game.
using Address = uintptr_t;
using Constructor = Address(__fastcall*)(Address, Address, Address, Address, Address, Address);
Constructor original = nullptr;
void* target = nullptr;

// Json::Value stores its type at +8. The first tree node holds the name
// at +32 and the value at +48 (sub_1401FEE50, sub_140707080).
Address firstNode(Address value, unsigned char type)
{
    if (!value || *reinterpret_cast<const unsigned char*>(value + 8) != type)
        return 0;
    const auto tree = *reinterpret_cast<const Address*>(value);
    if (!tree)
        return 0;
    const auto head = *reinterpret_cast<const Address*>(tree);
    const auto first = *reinterpret_cast<const Address*>(head);
    return first == head ? 0 : first;
}

const char* nameOf(Address element)
{
    const Address node = firstNode(element, 7);
    const char* key = node ? *reinterpret_cast<const char* const*>(node + 32) : nullptr;
    return key ? key : "";
}

Address firstControl(Address element)
{
    const Address node = firstNode(element, 7);
    if (!node)
        return 0;
    using Lookup = Address(__fastcall*)(Address, const char*);
    auto lookup = reinterpret_cast<Lookup>(mem::resolve(0x707080));
    const Address child = firstNode(lookup(node + 48, "controls"), 6);
    return child ? child + 48 : 0;
}

struct Choice { Address element; bool skip; };

Choice selectControl(Address scope, Address element)
{
    __try
    {
        // The namespace is an MSVC string. "start" fits inline.
        if (!scope || *reinterpret_cast<const size_t*>(scope + 16) != 5 ||
            std::memcmp(reinterpret_cast<const void*>(scope), "start", 5) != 0)
            return {element, false};

        const char* key = nameOf(element);
        if (!std::strcmp(key, "@achievements_button") ||
            !std::strcmp(key, "xbl_btn@column_frame") ||
            !std::strcmp(key, "feedback_btn@column_frame") ||
            !std::strcmp(key, "signingin") ||
            !std::strcmp(key, "@start.realms_pending_invite_panel"))
            return {element, true};

        if (!std::strcmp(key, "@stacked_row"))
        {
            const char* child = nameOf(firstControl(element));
            return {element, !std::strcmp(child, "@achievements_button") ||
                             !std::strcmp(child, "@buy_game_button")};
        }
        if (!std::strcmp(key, "stacked_columns"))
        {
            const Address column = firstControl(element);
            if (!std::strcmp(nameOf(column), "@stacked_col"))
            {
                const Address settings = firstControl(column);
                if (!std::strcmp(nameOf(settings), "@settings_button"))
                    return {settings, false};
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return {element, false};
}

Address __fastcall buildChild(Address out, Address registry, Address context,
                              Address bindings, Address scope, Address element)
{
    const Choice choice = selectControl(scope, element);
    // Passing the existing settings definition directly to the full-width
    // row removes the two-column store layout, including its focus targets.
    const Address result = original(out, registry, context, bindings, scope, choice.element);
    if (choice.skip && result == out && out)
        *reinterpret_cast<unsigned char*>(out) = 1;
    if (choice.element != element)
        MC_LOG("[StartLayout] Native Settings moved below Play");
    return result;
}
// ScreenView::tick calls this after the controller has updated its
// bindings, before consuming the layout dirty bits (0x1ECA8C..0x1ECAE9).
using Layout = void(__fastcall*)(Address, bool);
Layout originalLayout = nullptr;
void* layoutTarget = nullptr;

struct Children
{
    Address begin, end;
    size_t count() const
    {
        return begin && end >= begin && (end - begin) % 16 == 0 &&
               end - begin <= 256 * 16 ? (end - begin) / 16 : 0;
    }
    Address at(size_t i) const
    {
        return i < count() ? *reinterpret_cast<const Address*>(begin + i * 16) : 0;
    }
};

Children children(Address control)
{
    return control ? *reinterpret_cast<const Children*>(control + 0x78) : Children{};
}

bool named(Address control, const char* name)
{
    if (!control)
        return false;
    const auto str = control + 0x18;
    const auto len = *reinterpret_cast<const size_t*>(str + 16);
    if (len != std::strlen(name))
        return false;
    const auto data = *reinterpret_cast<const size_t*>(str + 24) >= 16
        ? *reinterpret_cast<const Address*>(str) : str;
    return data && std::memcmp(reinterpret_cast<const void*>(data), name, len) == 0;
}

struct Panels { Address rows{}, online{}, invites{}; };

void locate(Address node, Panels& panels, unsigned depth, unsigned& budget)
{
    if (!node || !depth || !budget)
        return;
    --budget;
    if (named(node, "stacked_rows"))
        panels.rows = node;
    else if (named(node, "stacked_column"))
        panels.online = node;
    else if (named(node, "realms_pending_invite_panel"))
        panels.invites = node;
    else
    {
        auto list = children(node);
        for (size_t i = 0; i < list.count() && budget; ++i)
            locate(list.at(i), panels, depth - 1, budget);
    }
}

bool hide(Address control)
{
    if (!control || !(*reinterpret_cast<const unsigned char*>(control + 0x58) & 2))
        return false;
    using Visibility = void(__fastcall*)(Address, bool);
    reinterpret_cast<Visibility>(mem::resolve(0xA6650))(control, false);
    return true;
}

// The game's dimension parser (0x204230) emits 12-byte terms. Only
// adjust a single plain percentage or pixel size, never a compound formula.
struct Term { int unit; float amount; int operation; };
static_assert(sizeof(Term) == 12);

bool setDimension(Address control, bool width, float value)
{
    if (!control)
        return false;
    using Component = Address(__fastcall*)(Address);
    const Address layout = reinterpret_cast<Component>(mem::resolve(0x798A0))(control);
    if (!layout)
        return false;
    const auto* terms = reinterpret_cast<const Address*>(layout + (width ? 896 : 920));
    if (!terms[0] || terms[1] - terms[0] != sizeof(Term))
        return false;
    auto& term = *reinterpret_cast<Term*>(terms[0]);
    if (width ? (term.unit != 1 || !(term.amount >= 0.49f && term.amount <= 1.001f))
              : (term.unit != 0 || term.amount != 32.f))
        return false;
    if (term.amount == value)
        return false;
    term.amount = value;
    return true;
}

float expand(float start, float elapsed)
{
    const float remaining = 1.f - std::clamp(elapsed / 0.28f, 0.f, 1.f);
    return 1.f - (1.f - start) * remaining * remaining * remaining;
}

void updateExisting(Address view)
{
    // Other ScreenViews also tick between two updates of the title screen.
    // Keep timing tied to title activity, independent of those intervening calls.
    using Clock = std::chrono::steady_clock;
    static thread_local Clock::time_point started{}, lastSeen{};
    static thread_local Address previousRoot = 0;
    static thread_local bool settled = false;
    static thread_local bool reported = false;
    __try
    {
        const auto controller = *reinterpret_cast<const Address*>(view + 0x98);
        if (!controller || *reinterpret_cast<const Address*>(controller) !=
            mem::resolve(vt::StartMenuScreenController))
            return;
        const auto tree = *reinterpret_cast<const Address*>(view + 0xA8);
        const auto root = tree ? *reinterpret_cast<const Address*>(tree) : 0;
        if (!root)
            return;
        auto& flags = *reinterpret_cast<unsigned*>(tree + 0x10);
        const auto now = Clock::now();
        if (!previousRoot || now - lastSeen > std::chrono::milliseconds(600))
        {
            started = now;
            settled = false;
        }
        lastSeen = now;
        if (root == previousRoot && settled && !flags)
            return;
        const float elapsed = std::chrono::duration<float>(now - started).count();
        Panels panels{};
        unsigned budget = 512;
        locate(root, panels, 12, budget);
        const auto rows = children(panels.rows);
        const auto online = children(panels.online);
        if (!named(online.at(0), "lang_btn") || rows.count() < 2 || rows.count() > 4)
        {
            if (!reported)
                MC_LOG("[StartLayout] Unrecognized native panels: rows=%zu online=%zu", rows.count(), online.count());
            reported = true;
            return;
        }
        bool changed = hide(panels.invites);
        for (size_t i = 1; i < online.count(); ++i)
        {
            const Address item = online.at(i);
            if (named(item, "feedback_btn") || named(item, "xbl_btn") || named(item, "signingin"))
                changed |= hide(item);
        }
        // An already constructed vanilla screen has a split Options/Store
        // row. New screens built by buildChild have just Play and Options.
        size_t options = 1;
        Address widthTarget = rows.at(1);
        for (size_t i = 1; i < rows.count(); ++i)
        {
            const auto split = children(rows.at(i)).at(0);
            if (!named(split, "stacked_columns"))
                continue;
            const auto columns = children(split);
            if (columns.count() != 2 || !columns.at(0) || !columns.at(1))
                continue;
            options = i;
            widthTarget = columns.at(0);
            changed |= hide(columns.at(1));
            break;
        }
        for (size_t i = 1; i < rows.count(); ++i)
        {
            if (i == options)
                continue;
            const auto row = rows.at(i);
            // The achievements visibility binding can re-enable its parent.
            // Remove the button from navigation as well as collapsing its row.
            changed |= hide(children(row).at(0));
            changed |= hide(row);
            changed |= setDimension(row, false, 0.f);
        }
        changed |= setDimension(rows.at(0), true, expand(0.80f, elapsed));
        changed |= setDimension(widthTarget, true, expand(0.50f, elapsed - 0.055f));
        settled = elapsed >= 0.335f;
        if (changed)
            flags |= 3u;
        if (!previousRoot || elapsed == 0.f)
            MC_LOG("[StartLayout] Live menu: rows=%zu online=%zu updated=%d", rows.count(), online.count(), int(changed));
        previousRoot = root;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        if (!reported)
            MC_LOG_ERROR("[StartLayout] Could not read live menu");
        reported = true;
    }
}

void __fastcall applyLayout(Address view, bool initial)
{
    if (view)
        updateExisting(view);
    originalLayout(view, initial);
}
} // namespace

void installNativeLayout()
{
    if (target)
        return;
    const Address ctor = mem::resolve(0x1FEE50);
    if (mem::read<uint64_t>(ctor) != 0x5541544157565540ULL ||
        mem::read<uint64_t>(mem::resolve(0x707080)) != 0x8B4840EC83485340ULL ||
        !hook::create(reinterpret_cast<void*>(ctor), reinterpret_cast<void*>(&buildChild),
                      reinterpret_cast<void**>(&original)))
    {
        MC_LOG_ERROR("[StartLayout] Unsupported UI factory or hook failed");
        return;
    }
    target = reinterpret_cast<void*>(ctor);
    const auto apply = mem::resolve(0x1F1520);
    if (mem::read<uint64_t>(apply) == 0xC74850EC83485740ULL &&
        mem::read<uint64_t>(mem::resolve(0xA6650)) == 0x8B4860EC83485641ULL &&
        hook::create(reinterpret_cast<void*>(apply), reinterpret_cast<void*>(&applyLayout),
                     reinterpret_cast<void**>(&originalLayout)))
        layoutTarget = reinterpret_cast<void*>(apply);
    else
        MC_LOG_ERROR("[StartLayout] Live layout hook unavailable");
}

void uninstallNativeLayout()
{
    if (layoutTarget)
        hook::remove(layoutTarget);
    layoutTarget = nullptr;
    if (target)
        hook::remove(target);
    target = nullptr;
}
} // namespace mc::startscreen
