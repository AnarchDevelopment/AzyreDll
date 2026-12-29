#include "KeyGateHook.hpp"

#include "Framework/Log.hpp"

#include <windows.h>

#include <atomic>

namespace mc::keygate {

namespace {

// El pump del juego corre en su hilo de UI; el panel corre en el de render.
// Todo el estado se consulta con atomicos: el hook no puede bloquearse.
std::atomic<bool> g_armed{false};
std::atomic<bool> g_tBlockArmed{false};
std::atomic<uint64_t> g_grace{0};
std::atomic<uint32_t> g_blocked{0};

bool ownsInput()
{
    if (g_armed.load(std::memory_order_relaxed))
        return true;

    const uint64_t grace = g_grace.load(std::memory_order_relaxed);
    return grace != 0 && GetTickCount64() < grace;
}

} // namespace

bool panelOpen() { return g_armed.load(std::memory_order_relaxed); }

void gateMessage(MSG* msg)
{
    if (!msg)
        return;

    if (g_tBlockArmed.load(std::memory_order_relaxed) &&
        (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) &&
        msg->wParam == 'T')
    {
        msg->message = WM_NULL;
        msg->wParam = 0;
        msg->lParam = 0;
        return;
    }

    if (!ownsInput())
        return;

    // A key held before opening the panel still needs its release.
    switch (msg->message)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
    case WM_UNICHAR:
        msg->message = WM_NULL;
        msg->wParam = 0;
        msg->lParam = 0;
        if (g_blocked.fetch_add(1, std::memory_order_relaxed) == 0)
            MC_LOG("[KeyGate] game keyboard input neutralized");
        break;

    default:
        break;
    }
}

void setArmed(bool armed)
{
    if (armed)
    {
        g_grace.store(0, std::memory_order_relaxed);
        g_armed.store(true, std::memory_order_relaxed);
        return;
    }

    if (g_armed.exchange(false, std::memory_order_relaxed))
        g_grace.store(GetTickCount64() + 250ull, std::memory_order_relaxed);
}

void setTBlockArmed(bool armed)
{
    g_tBlockArmed.store(armed, std::memory_order_relaxed);
}

bool shouldBlockT()
{
    return g_tBlockArmed.load(std::memory_order_relaxed);
}

bool shouldCaptureKeyboard()
{
    return ownsInput();
}


}
