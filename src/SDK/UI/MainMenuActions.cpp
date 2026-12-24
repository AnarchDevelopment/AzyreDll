#include "MainMenuActions.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Menu.hpp"
#include "Modules/impl/Interface/Interface.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"
#include "SDK/Engine/VTable/VTables.hpp"

#include <atomic>
#include <windows.h>

namespace mc::mainmenu
{
namespace
{
using TickFn = uintptr_t(__fastcall*)(void*);
using ActionFn = int(__fastcall*)(void*, int, void*);
using SelectFn = uintptr_t(__fastcall*)(void*, int, int, int);

TickFn g_originalTick = nullptr;
TickFn g_originalPlayTick = nullptr;
SelectFn g_originalPlaySelection = nullptr;
ActionFn g_originalCreateWorldAction = nullptr;
ActionFn g_originalEditWorldAction = nullptr;
ActionFn g_originalAddServerAction = nullptr;
ActionFn g_originalStartActions[3]{};
void* g_startActionTargets[3]{};
thread_local bool g_allowNativePlayCallback = false;
std::atomic<uintptr_t> g_controller{0};
std::atomic<uintptr_t> g_playController{0};
std::atomic<ULONGLONG> g_lastTick{0};
std::atomic<ULONGLONG> g_lastPlayTick{0};
// 0 = waiting to identify the injection screen, 1 = injected at title,
// -1 = injection happened after gameplay was already active.
std::atomic<int> g_eligibility{0};
std::atomic<bool> g_startScreenActive{false};
std::atomic<bool> g_releaseMousePending{false};

bool shouldBlockNativePlayCallbacks()
{
    // Native controls are suppressed only while the opt-in replacement UI is
    // enabled. In particular, a stale mouse-release latch must never disable
    // vanilla buttons after Custom Interface has been turned off.
    return gui::customInterface() &&
        (g_startScreenActive.load(std::memory_order_acquire) ||
         g_releaseMousePending.load(std::memory_order_acquire));
}

int gateStartAction(ActionFn original, void* closure, int a2, void* a3)
{
    if (shouldBlockNativePlayCallbacks() && !g_allowNativePlayCallback)
        return 0;
    return original ? original(closure, a2, a3) : 0;
}

int __fastcall startPlayActionGate(void* closure, int a2, void* a3)
{
    return gateStartAction(g_originalStartActions[0], closure, a2, a3);
}

int __fastcall startOptionsActionGate(void* closure, int a2, void* a3)
{
    return gateStartAction(g_originalStartActions[1], closure, a2, a3);
}

int __fastcall startSkinsActionGate(void* closure, int a2, void* a3)
{
    return gateStartAction(g_originalStartActions[2], closure, a2, a3);
}

uintptr_t __fastcall playSelectionGate(void* model, int index, int mode, int group)
{
    if (shouldBlockNativePlayCallbacks() && !g_allowNativePlayCallback)
        return 8; // Match PlayScreenSelectItem's native handled result.
    return g_originalPlaySelection
        ? g_originalPlaySelection(model, index, mode, group) : 8;
}

int __fastcall createWorldActionGate(void* closure, int a2, void* a3)
{
    if (shouldBlockNativePlayCallbacks() && !g_allowNativePlayCallback)
        return 0;
    return g_originalCreateWorldAction
        ? g_originalCreateWorldAction(closure, a2, a3) : 0;
}

int __fastcall editWorldActionGate(void* closure, int a2, void* a3)
{
    if (shouldBlockNativePlayCallbacks() && !g_allowNativePlayCallback)
        return 0;
    return g_originalEditWorldAction
        ? g_originalEditWorldAction(closure, a2, a3) : 0;
}

int __fastcall addServerActionGate(void* closure, int a2, void* a3)
{
    if (shouldBlockNativePlayCallbacks() && !g_allowNativePlayCallback)
        return 0;
    return g_originalAddServerAction
        ? g_originalAddServerAction(closure, a2, a3) : 0;
}

uintptr_t vtableFor(Action action)
{
    switch (action)
    {
    case Action::Play: return vt::StartMenuPlayAction;
    case Action::Options: return vt::StartMenuOptionsAction;
    case Action::Skins: return vt::StartMenuSkinsAction;
    default: return 0;
    }
}

bool invokePlayClosure(uintptr_t actionVtable)
{
    const uintptr_t controller = playScreenController();
    const uintptr_t table = mem::resolve(actionVtable);
    if (!controller || !table ||
        !mem::isReadable(table, 3 * sizeof(uintptr_t)))
        return false;

    uintptr_t function = 0;
    if (!mem::rawRead(&function, table + 2 * sizeof(uintptr_t), sizeof(function)) ||
        !function || !mem::isReadable(function, 8))
        return false;

    struct Closure { uintptr_t vtable; uintptr_t controller; } closure{table, controller};
    // Both verified actions are nullary PlayScreenController std::function
    // callbacks. Stop the overlay before the native screen is pushed.
    g_lastTick.store(0, std::memory_order_relaxed);
    g_lastPlayTick.store(0, std::memory_order_relaxed);
    g_playController.store(0, std::memory_order_relaxed);
    const bool previousAllow = g_allowNativePlayCallback;
    g_allowNativePlayCallback = true;
    reinterpret_cast<ActionFn>(function)(&closure, 0, nullptr);
    g_allowNativePlayCallback = previousAllow;
    return true;
}

uintptr_t __fastcall startMenuTick(void* self)
{
    if (self)
    {
        int waiting = 0;
        g_eligibility.compare_exchange_strong(waiting, 1,
            std::memory_order_relaxed);
        g_controller.store(reinterpret_cast<uintptr_t>(self),
            std::memory_order_relaxed);
        g_lastTick.store(GetTickCount64(), std::memory_order_relaxed);
    }
    return g_originalTick ? g_originalTick(self) : 0;
}

uintptr_t __fastcall playScreenTick(void* self)
{
    if (self && mem::isReadable(reinterpret_cast<uintptr_t>(self), sizeof(uintptr_t)) &&
        mem::read<uintptr_t>(reinterpret_cast<uintptr_t>(self)) ==
            mem::resolve(vt::PlayScreenController))
    {
        g_playController.store(reinterpret_cast<uintptr_t>(self),
            std::memory_order_relaxed);
        g_lastPlayTick.store(GetTickCount64(), std::memory_order_relaxed);
    }
    return g_originalPlayTick ? g_originalPlayTick(self) : 0;
}
}

bool install()
{
    if (!hook::initialize())
    {
        MC_LOG_ERROR("[StartMenu] MinHook initialization failed");
        return false;
    }

    void* target = reinterpret_cast<void*>(mem::resolve(
        off::fn::StartMenuControllerTick));
    if (!target || !mem::isReadable(reinterpret_cast<uintptr_t>(target), 8))
    {
        MC_LOG_ERROR("[StartMenu] controller tick RVA could not be resolved");
        return false;
    }

    struct PlayActionHook
    {
        uintptr_t rva;
        void* detour;
        void** original;
        const char* name;
    };
    PlayActionHook actionHooks[] = {
        {off::fn::PlayScreenSelectItem, reinterpret_cast<void*>(&playSelectionGate),
         reinterpret_cast<void**>(&g_originalPlaySelection), "selection"},
        {off::fn::PlayScreenCreateWorldAction, reinterpret_cast<void*>(&createWorldActionGate),
         reinterpret_cast<void**>(&g_originalCreateWorldAction), "create-world"},
        {off::fn::PlayScreenEditWorldAction, reinterpret_cast<void*>(&editWorldActionGate),
         reinterpret_cast<void**>(&g_originalEditWorldAction), "edit-world"},
        {off::fn::PlayScreenAddServerAction, reinterpret_cast<void*>(&addServerActionGate),
         reinterpret_cast<void**>(&g_originalAddServerAction), "add-server"},
    };
    for (const auto& action : actionHooks)
    {
        void* actionTarget = reinterpret_cast<void*>(mem::resolve(action.rva));
        if (!actionTarget || !mem::isReadable(reinterpret_cast<uintptr_t>(actionTarget), 8) ||
            !hook::create(actionTarget, action.detour, action.original))
            MC_LOG_ERROR("[StartMenu] native %s input gate failed", action.name);
        else
            MC_LOG("[StartMenu] native %s input gate installed", action.name);
    }

    const uintptr_t startActionVtables[] = {
        vt::StartMenuPlayAction, vt::StartMenuOptionsAction, vt::StartMenuSkinsAction,
    };
    void* startActionDetours[] = {
        reinterpret_cast<void*>(&startPlayActionGate),
        reinterpret_cast<void*>(&startOptionsActionGate),
        reinterpret_cast<void*>(&startSkinsActionGate),
    };
    const char* startActionNames[] = { "play", "options", "skins" };
    for (size_t i = 0; i < std::size(startActionVtables); ++i)
    {
        const uintptr_t table = mem::resolve(startActionVtables[i]);
        uintptr_t callOperator = 0;
        if (!table || !mem::isReadable(table, 3 * sizeof(uintptr_t)) ||
            !mem::rawRead(&callOperator, table + 2 * sizeof(uintptr_t), sizeof(callOperator)) ||
            !callOperator || !mem::isReadable(callOperator, 8) ||
            !hook::create(reinterpret_cast<void*>(callOperator),
                startActionDetours[i],
                reinterpret_cast<void**>(&g_originalStartActions[i])))
        {
            MC_LOG_ERROR("[StartMenu] native %s action gate failed", startActionNames[i]);
            continue;
        }
        g_startActionTargets[i] = reinterpret_cast<void*>(callOperator);
        MC_LOG("[StartMenu] native %s action gate installed", startActionNames[i]);
    }

    if (!hook::create(target, reinterpret_cast<void*>(&startMenuTick),
                      reinterpret_cast<void**>(&g_originalTick)))
    {
        MC_LOG_ERROR("[StartMenu] controller tick hook failed");
        return false;
    }

    void* playTarget = reinterpret_cast<void*>(mem::resolve(
        off::fn::PlayScreenControllerTick));
    if (!playTarget || !mem::isReadable(reinterpret_cast<uintptr_t>(playTarget), 8) ||
        !hook::create(playTarget, reinterpret_cast<void*>(&playScreenTick),
                      reinterpret_cast<void**>(&g_originalPlayTick)))
    {
        hook::remove(target);
        g_originalTick = nullptr;
        MC_LOG_ERROR("[StartMenu] play-screen detector hook failed");
        return false;
    }
    MC_LOG("[StartMenu] title-screen detector installed");
    return true;
}

void uninstall()
{
    void* target = reinterpret_cast<void*>(mem::resolve(
        off::fn::StartMenuControllerTick));
    if (target && g_originalTick)
        hook::remove(target);
    void* playTarget = reinterpret_cast<void*>(mem::resolve(
        off::fn::PlayScreenControllerTick));
    if (playTarget && g_originalPlayTick)
        hook::remove(playTarget);
    const uintptr_t actionRvas[] = {
        off::fn::PlayScreenSelectItem,
        off::fn::PlayScreenCreateWorldAction,
        off::fn::PlayScreenEditWorldAction,
        off::fn::PlayScreenAddServerAction,
    };
    for (const uintptr_t rva : actionRvas)
    {
        void* actionTarget = reinterpret_cast<void*>(mem::resolve(rva));
        if (actionTarget)
            hook::remove(actionTarget);
    }
    for (size_t i = 0; i < std::size(g_startActionTargets); ++i)
    {
        if (g_startActionTargets[i])
            hook::remove(g_startActionTargets[i]);
        g_startActionTargets[i] = nullptr;
        g_originalStartActions[i] = nullptr;
    }
    g_originalTick = nullptr;
    g_originalPlayTick = nullptr;
    g_originalPlaySelection = nullptr;
    g_originalCreateWorldAction = nullptr;
    g_originalEditWorldAction = nullptr;
    g_originalAddServerAction = nullptr;
    g_startScreenActive.store(false, std::memory_order_release);
    g_releaseMousePending.store(false, std::memory_order_release);
    g_controller.store(0, std::memory_order_relaxed);
    g_playController.store(0, std::memory_order_relaxed);
    g_lastTick.store(0, std::memory_order_relaxed);
    g_lastPlayTick.store(0, std::memory_order_relaxed);
}

void observeLocalPlayer(bool present)
{
    if (!present)
        return;

    int waiting = 0;
    g_eligibility.compare_exchange_strong(waiting, -1,
        std::memory_order_relaxed);
}

bool active()
{
    if (g_eligibility.load(std::memory_order_relaxed) != 1)
        return false;
    const ULONGLONG last = g_lastTick.load(std::memory_order_relaxed);
    return last != 0 && GetTickCount64() - last < 150;
}

bool invoke(Action action)
{
    const uintptr_t controller = g_controller.load(std::memory_order_relaxed);
    const uintptr_t table = mem::resolve(vtableFor(action));
    if (!controller || !mem::isReadable(controller, sizeof(uintptr_t)) ||
        !table || !mem::isReadable(table, 3 * sizeof(uintptr_t)))
        return false;

    uintptr_t function = 0;
    if (!mem::rawRead(&function, table + 2 * sizeof(uintptr_t),
                      sizeof(function)) ||
        !function || !mem::isReadable(function, 8))
        return false;

    // The native start-menu controls store std::function closures as
    // {vtable, StartMenuScreenController*}. Calling the verified call operator
    // retains the game's normal screen factory and stack lifecycle.
    struct Closure
    {
        uintptr_t vtable;
        uintptr_t controller;
    } closure{table, controller};

    // Stop drawing over the screen the native action is about to push. The
    // title hook will make the overlay eligible again only when the title
    // controller becomes active on return.
    g_lastTick.store(0, std::memory_order_relaxed);
    const bool previousAllow = g_allowNativePlayCallback;
    g_allowNativePlayCallback = true;
    reinterpret_cast<ActionFn>(function)(&closure, 0, nullptr);
    g_allowNativePlayCallback = previousAllow;
    return true;
}

bool playScreenActive()
{
    const ULONGLONG last = g_lastPlayTick.load(std::memory_order_relaxed);
    return last != 0 && GetTickCount64() - last < 250;
}

uintptr_t playScreenController()
{
    if (!playScreenActive())
        return 0;
    return g_playController.load(std::memory_order_relaxed);
}

void suspendPlayScreenOverlay()
{
    g_lastTick.store(0, std::memory_order_relaxed);
    g_lastPlayTick.store(0, std::memory_order_relaxed);
    g_playController.store(0, std::memory_order_relaxed);
}

bool invokePlayCreateWorld()
{
    return invokePlayClosure(vt::PlayScreenCreateWorldAction);
}

bool invokePlayAddServer()
{
    return invokePlayClosure(vt::PlayScreenAddServerAction);
}

bool invokePlaySelection(uintptr_t model, int index, int mode, int group)
{
    const uintptr_t target = mem::resolve(off::fn::PlayScreenSelectItem);
    if (!target || !mem::isReadable(target, 8))
        return false;

    const bool previousAllow = g_allowNativePlayCallback;
    g_allowNativePlayCallback = true;
    uintptr_t result = 0;
    __try
    {
        result = reinterpret_cast<SelectFn>(target)(
            reinterpret_cast<void*>(model), index, mode, group);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_allowNativePlayCallback = previousAllow;
        MC_LOG_ERROR("[StartMenu] native selection callback raised an exception");
        return false;
    }
    g_allowNativePlayCallback = previousAllow;
    return result != 0;
}

void setStartScreenActive(bool active)
{
    if (active)
    {
        g_releaseMousePending.store(false, std::memory_order_release);
        g_startScreenActive.store(true, std::memory_order_release);
        return;
    }

    g_startScreenActive.store(false, std::memory_order_release);
    const bool mouseHeld =
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
        (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
        (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    g_releaseMousePending.store(mouseHeld, std::memory_order_release);
}

bool startScreenActive()
{
    return shouldBlockNativePlayCallbacks();
}
}
