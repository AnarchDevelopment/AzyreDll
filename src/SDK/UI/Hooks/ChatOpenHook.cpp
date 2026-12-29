#include "ChatOpenHook.hpp"
#include "KeyGateHook.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"

#include <atomic>
#include <cstring>

namespace mc::chatopen {
namespace {

// The game has already checked its screen stack at these two entry points.
// Both would immediately construct ChatScreen through 0x1CED20.
constexpr uintptr_t kChat = 0x1C76F0;
constexpr uintptr_t kCommand = 0x1C7A90;
using Open = void(__fastcall*)(void*);
Open chat = nullptr, command = nullptr;
std::atomic<bool> enabled{false};
std::atomic<Request> pending{Request::None};

void __fastcall openChat(void* owner)
{
    if (enabled.load())
        pending.store(Request::Chat);
    else
        chat(owner);
}

void __fastcall openCommand(void* owner)
{
    if (enabled.load())
        pending.store(Request::Command);
    else
        command(owner);
}

// CoreWindow can enqueue input without passing through the Win32 message
// filter. Key codes are the byte at event+4, and the state is the first int.
constexpr uintptr_t kFeedKey = 0x6B8720;
using FeedKey = void(__fastcall*)(unsigned char, int);
FeedKey originalKey = nullptr;

void __fastcall feedKey(unsigned char key, int state)
{
    // Keep releases for movement keys held before opening chat. ImGui
    // samples the physical keyboard independently, including E and Escape.
    if (state && enabled.load() &&
        (keygate::shouldCaptureKeyboard() || pending.load() != Request::None))
        return;
    originalKey(key, state);
}

bool attachKeys()
{
    constexpr unsigned char signature[] = {0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20};
    unsigned char actual[sizeof(signature)]{};
    const auto addr = mem::resolve(kFeedKey);
    return mem::rawRead(actual, addr, sizeof(actual)) &&
           !std::memcmp(actual, signature, sizeof(signature)) &&
           hook::create(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(&feedKey),
                        reinterpret_cast<void**>(&originalKey));
}

bool attach(uintptr_t rva, Open replacement, Open& original)
{
    constexpr unsigned char signature[] = {0x40,0x57,0x48,0x83,0xEC,0x50,0x48,0xC7,0x44,0x24,0x20,0xFE};
    unsigned char actual[sizeof(signature)]{};
    const auto addr = mem::resolve(rva);
    return mem::rawRead(actual, addr, sizeof(actual)) &&
           !std::memcmp(actual, signature, sizeof(signature)) &&
           hook::create(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(replacement),
                        reinterpret_cast<void**>(&original));
}
}

void setArmed(bool armed)
{
    enabled.store(armed);
    if (!armed)
        pending.store(Request::None);
}

bool armed() { return enabled.load(); }
Request consume() { return pending.exchange(Request::None); }

bool install()
{
    if (chat && command)
        return true;
    if (!attach(kChat, openChat, chat) || !attach(kCommand, openCommand, command))
    {
        uninstall();
        MC_LOG_ERROR("[Chat] ChatScreen interception unavailable");
        return false;
    }
    if (!attachKeys())
        MC_LOG_ERROR("[Chat] Native keyboard gate unavailable");
    MC_LOG("[Chat] ChatScreen and command factories intercepted");
    return true;
}

void uninstall()
{
    setArmed(false);
    if (originalKey) hook::remove(reinterpret_cast<void*>(mem::resolve(kFeedKey)));
    originalKey = nullptr;
    if (chat) hook::remove(reinterpret_cast<void*>(mem::resolve(kChat)));
    if (command) hook::remove(reinterpret_cast<void*>(mem::resolve(kCommand)));
    chat = command = nullptr;
}
}
