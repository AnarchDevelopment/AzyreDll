// Standalone test. Link ChatOpenHook.cpp and KeyGateHook.cpp with this file.
#include "SDK/UI/Hooks/ChatOpenHook.hpp"
#include "SDK/UI/Hooks/KeyGateHook.hpp"
#include "Framework/Memory.hpp"
#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "SDK/Client/ClientOffsets.hpp"
#include <windows.h>
#include <cassert>
#include <cstring>

using Handler = void(__fastcall*)(void*);
Handler callbacks[2]{};
using Key = void(__fastcall*)(unsigned char, int);
Key keyboard{};
int keyCalls{};
void __fastcall nativeKey(unsigned char, int) { ++keyCalls; }
int originalCalls{};
bool mismatch{};
void __fastcall native(void*) { ++originalCalls; }

void mc::log::write(const char*, ...) {}
uintptr_t mc::mem::resolve(uintptr_t rva) { return rva; }
bool mc::mem::rawRead(void* dst, uintptr_t addr, size_t size)
{
    if (addr == 0x6B8720)
    {
        constexpr unsigned char sig[] = {0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20};
        assert(size == sizeof(sig));
        std::memcpy(dst, sig, size);
        return true;
    }
    constexpr unsigned char bytes[] = {0x40,0x57,0x48,0x83,0xEC,0x50,0x48,0xC7,0x44,0x24,0x20,0xFE};
    if (size != sizeof(bytes) || (mismatch && addr == 0x1C7A90))
        return false;
    std::memcpy(dst, bytes, size);
    return true;
}
bool mc::hook::create(void* address, void* detour, void** original)
{
    if (uintptr_t(address) == 0x6B8720)
    {
        keyboard = reinterpret_cast<Key>(detour);
        *original = reinterpret_cast<void*>(&nativeKey);
        return true;
    }
    callbacks[uintptr_t(address) == 0x1C7A90] = reinterpret_cast<Handler>(detour);
    *original = reinterpret_cast<void*>(&native);
    return true;
}
void mc::hook::remove(void* address)
{
    if (uintptr_t(address) == 0x6B8720)
        keyboard = nullptr;
    else
        callbacks[uintptr_t(address) == 0x1C7A90] = nullptr;
}

int main()
{
    using namespace mc;
    using chatopen::Request;
    const char* fields[off::chat::MessageSize]{};
    fields[0x08] = "i";
    fields[0x28] = "IosefStalin";
    fields[0x48] = "<IosefStalin> i";
    const auto line = std::string("<") + fields[off::chat::MsgSourceName] +
                      "> " + fields[off::chat::MsgVariant];
    assert(line == fields[off::chat::MsgText]);
    mismatch = true;
    assert(!chatopen::install() && !callbacks[0] && !callbacks[1]);
    mismatch = false;
    assert(chatopen::install());
    for (auto callback : callbacks) callback(nullptr);
    assert(originalCalls == 2);
    chatopen::setArmed(true);
    for (int i = 0; i < 2; ++i)
    {
        callbacks[i](nullptr);
        assert(chatopen::consume() == (i ? Request::Command : Request::Chat));
        assert(chatopen::consume() == Request::None && originalCalls == 2);
    }
    assert(keyboard);
    keyboard('E', 1);
    assert(keyCalls == 1);
    callbacks[0](nullptr);
    keyboard('E', 1);
    keygate::setArmed(true);
    chatopen::consume();
    keyboard('E', 1);
    keyboard(VK_ESCAPE, 1);
    assert(keyCalls == 1);
    keyboard('W', 0);
    assert(keyCalls == 2);
    keygate::setArmed(false);
    keyboard(VK_ESCAPE, 1);
    assert(keyCalls == 2);
    callbacks[0](nullptr);
    chatopen::setArmed(false);
    keyboard('E', 1);
    assert(keyCalls == 3);
    assert(chatopen::consume() == Request::None);
    for (auto callback : callbacks) callback(nullptr);
    assert(originalCalls == 4);
    chatopen::uninstall();
    assert(!callbacks[0] && !callbacks[1]);

    assert(!keyboard);
    Sleep(260);
    for (bool open : {false, true})
    {
        keygate::setArmed(open);
        for (UINT type : {WM_MOUSEMOVE, WM_MOUSEWHEEL, WM_LBUTTONDOWN, WM_KEYUP})
        {
            MSG msg{};
            msg.message = type;
            keygate::gateMessage(&msg);
            assert(msg.message == type);
        }
        MSG key{};
        key.message = WM_KEYDOWN;
        keygate::gateMessage(&key);
        assert(key.message == (open ? WM_NULL : WM_KEYDOWN));
    }
    keygate::setArmed(false);
    assert(!keygate::panelOpen());
}
