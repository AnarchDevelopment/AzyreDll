#pragma once

#include "Commands/Command.hpp"

#include "Config/Config.hpp"

namespace mc {

class ConfigCommand : public Command
{
public:
    ConfigCommand()
        : Command("config", "config <save|load|delete> <name>", "save, load, or delete a config preset")
    {
    }

    void execute(const std::vector<std::string>& args) override
    {
        if (args.size() < 2)
        {
            commands::reply(commands::tag() + "§cUsage: §f" + commands::prefix() + usage());
            return;
        }

        const std::string sub = commands::toLower(args[0]);
        const std::string& name = args[1];

        bool ok = false;
        std::string action;
        if (sub == "save")
        {
            ok = config::savePreset(name);
            action = "saved";
        }
        else if (sub == "load")
        {
            ok = config::loadPreset(name);
            action = "loaded";
        }
        else if (sub == "delete" || sub == "del" || sub == "remove")
        {
            ok = config::deletePreset(name);
            action = "deleted";
        }
        else
        {
            commands::reply(commands::tag() + "§cUnknown action. Usage: §f" + commands::prefix() + usage());
            return;
        }

        if (ok)
            commands::reply(commands::tag() + "§fConfig §b" + name + "§f " + action + " successfully.");
        else
            commands::reply(commands::tag() + "§cCouldn't update config §f" + name + "§c. Check that it exists and try again.");
    }
};

MC_REGISTER_COMMAND(ConfigCommand);

}
