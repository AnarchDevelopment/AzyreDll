#pragma once

#include "Commands/Command.hpp"

#include "Config/Config.hpp"
#include "Input/KeyNames.hpp"
#include "Modules/ModuleManager.hpp"

namespace mc {

class BindCommand : public Command
{
public:
    BindCommand()
        : Command("bind", "bind <module> <key>", "assign or clear a module keybind")
    {
    }

    void execute(const std::vector<std::string>& args) override
    {
        if (args.size() < 2)
        {
            commands::reply(commands::tag() + "§cUsage: §f" + commands::prefix() + usage());
            return;
        }

        Module* m = commands::findModule(args[0]);
        if (!m)
        {
            commands::reply(commands::tag() + "§cNo module named §f" + args[0] + "§c was found.");
            return;
        }

        // NONE / RESET / CLEAR: desbindear
        std::string keyName = commands::toLower(args[1]);
        if (keyName == "none" || keyName == "reset" || keyName == "clear")
        {
            m->setKeybind(0);
            config::saveModule(m->name());
            commands::reply(commands::tag() + "§fCleared the keybind for §b" + m->name() + "§f.");
            return;
        }

        int key = input::keyCodeFromName(args[1]);
        if (key <= 0)
        {
            commands::reply(commands::tag() + "§cUnknown key §f" + args[1] + "§c. Use a valid key name.");
            return;
        }

        m->setKeybind(key);
        config::saveModule(m->name());
        commands::reply(commands::tag() + "§b" + m->name() + "§f is now bound to §b" +
                        input::keyName(key) + "§f.");
    }
};

MC_REGISTER_COMMAND(BindCommand);

}
