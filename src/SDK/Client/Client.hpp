#pragma once

#include "Framework/Memory.hpp"
#include "Framework/Math.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Engine/VTable/VTables.hpp"

#include <cstddef>
#include <string>


namespace mc {

class Client
{
public:
    Client() = default;
    explicit Client(uintptr_t a) : addr(a) {}

    bool valid() const
    {
        if (!addr || !mem::isReadable(addr, sizeof(uintptr_t)))
            return false;
        return mem::read<uintptr_t>(addr) == mem::resolve(vt::MinecraftClient);
    }
    uintptr_t address() const { return addr; }

    // The client owns Options through a shared_ptr at +0x2C0. IDA confirms
    // Options::save maps its 32-bit +0x148 field to `game_thirdperson`.
    uintptr_t optionsAddr() const
    {
        if (!valid())
            return 0;

        uintptr_t options = 0;
        if (!mem::rawRead(&options, addr + off::chain::ClientOptions,
                sizeof(options)) || !options ||
            !mem::isReadable(options + off::options::Perspective,
                sizeof(int)))
            return 0;
        return options;
    }

    int perspective() const
    {
        const uintptr_t options = optionsAddr();
        int value = -1;
        if (!options || !mem::rawRead(&value,
                options + off::options::Perspective, sizeof(value)) ||
            value < off::options::FirstPerson ||
            value > off::options::ThirdPersonFront)
            return -1;
        return value;
    }

    bool setPerspective(int value) const
    {
        if (value < off::options::FirstPerson ||
            value > off::options::ThirdPersonFront)
            return false;
        const uintptr_t options = optionsAddr();
        return options && mem::rawWrite(
            options + off::options::Perspective, &value, sizeof(value));
    }

    bool frameRateLimitEnabled(bool* value = nullptr) const
    {
        const uintptr_t options = optionsAddr();
        if (!options || !mem::isReadable(options + off::options::LimitFramerate, sizeof(uint8_t)))
            return false;

        uint8_t enabled = 0;
        if (!mem::rawRead(&enabled, options + off::options::LimitFramerate, sizeof(enabled)))
            return false;
        if (value)
            *value = enabled != 0;
        return true;
    }

    bool setFrameRateLimitEnabled(bool enabled) const
    {
        const uintptr_t options = optionsAddr();
        if (!options || !mem::isReadable(options + off::options::LimitFramerate, sizeof(uint8_t)))
            return false;

        const uint8_t value = enabled ? 1u : 0u;
        return mem::rawWrite(options + off::options::LimitFramerate, &value, sizeof(value));
    }

    bool viewBobbingEnabled(bool* value = nullptr) const
    {
        const uintptr_t options = optionsAddr();
        if (!options || !mem::isReadable(options + off::options::ViewBobbing,
                                         sizeof(uint8_t)))
            return false;

        uint8_t enabled = 0;
        if (!mem::rawRead(&enabled, options + off::options::ViewBobbing,
                          sizeof(enabled)))
            return false;
        if (value)
            *value = enabled != 0;
        return true;
    }

    // The active-screen stack is a vector of 16-byte shared_ptr entries.
    // Return only the top object pointer; callers must not invoke an
    // unverified virtual function on it.
    uintptr_t activeScreen() const
    {
        if (!valid())
            return 0;

        uintptr_t begin = 0;
        uintptr_t end = 0;
        if (!mem::rawRead(&begin, addr + 0x148, sizeof(begin)) ||
            !mem::rawRead(&end, addr + 0x150, sizeof(end)))
            return 0;
        if (!begin || end <= begin || end - begin < 0x10 ||
            end - begin > 0x1000 || ((end - begin) & 0x0F) != 0 ||
            !mem::isReadable(end - 0x10, 0x10))
            return 0;

        uintptr_t screen = 0;
        if (!mem::rawRead(&screen, end - 0x10, sizeof(screen)) ||
            !screen || !mem::isReadable(screen, sizeof(uintptr_t)))
            return 0;
        return screen;
    }

    size_t activeScreenDepth() const
    {
        if (!valid())
            return 0;

        uintptr_t begin = 0;
        uintptr_t end = 0;
        if (!mem::rawRead(&begin, addr + 0x148, sizeof(begin)) ||
            !mem::rawRead(&end, addr + 0x150, sizeof(end)) ||
            !begin || end < begin || end - begin > 0x1000 ||
            ((end - begin) & 0x0F) != 0)
            return 0;
        return static_cast<size_t>((end - begin) / 0x10);
    }

    // The active-screen stack is a std::vector<std::shared_ptr<Screen>> in
    // the Minecraft client object. sub_14004A9B0 uses +0x148 as begin and
    // +0x150 as end; the last shared_ptr owns the visible screen. Read only
    // the vector metadata and validate the object vtable. Do not dispatch a
    // screen virtual here: the name getter is not a Client method.
    bool chatOpen() const
    {
        if (!valid())
            return false;

        uintptr_t begin = 0;
        uintptr_t end = 0;
        if (!mem::rawRead(&begin, addr + 0x148, sizeof(begin)) ||
            !mem::rawRead(&end, addr + 0x150, sizeof(end)))
            return false;
        if (!begin || end <= begin || end - begin < 0x10 ||
            end - begin > 0x1000 || ((end - begin) & 0x0F) != 0)
            return false;
        if (!mem::isReadable(end - 0x10, 0x10))
            return false;

        uintptr_t screen = mem::read<uintptr_t>(end - 0x10);
        if (!screen || !mem::isReadable(screen, sizeof(uintptr_t)))
            return false;
        return mem::read<uintptr_t>(screen) == mem::resolve(vt::ChatScreen);
    }

    // VChatScreen keeps its editable std::string at +0x118 in this build.
    // The constructor initializes the string at +0x118 and the keyboard
    // handler appends/backspaces through the same object. Read-only mirror
    // for overlays; the game remains responsible for input and sending.
    std::string chatInputText() const
    {
        uintptr_t screen = activeScreen();
        if (!screen || mem::read<uintptr_t>(screen) != mem::resolve(vt::ChatScreen) ||
            !mem::isReadable(screen + 0x118, 0x20))
            return {};
        return mem::readString(screen + 0x118);
    }

    uintptr_t rendererAddr() const { return mem::read<uintptr_t>(addr + off::chain::ClientLevelRenderer); }
    uintptr_t chatAddr() const { return mem::read<uintptr_t>(addr + off::chain::ClientChat); }

    uintptr_t dimensionAddr() const
    {
        uintptr_t renderer = rendererAddr();
        if (!renderer)
            return 0;
        return mem::read<uintptr_t>(renderer + off::chain::RendererDimension);
    }

    uintptr_t levelAddrFromDimension() const
    {
        uintptr_t dim = dimensionAddr();
        if (!dim)
            return 0;
        return mem::read<uintptr_t>(dim + off::chain::DimensionLevel);
    }

    Vec4 camera() const
    {
        uintptr_t renderer = rendererAddr();
        if (!renderer)
            return {};
        return mem::read<Vec4>(renderer + off::chain::RendererCamera);
    }

private:
    uintptr_t addr = 0;
};

}
