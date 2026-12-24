#pragma once

#include "Commands/Command.hpp"

#include "Modules/ModuleManager.hpp"

namespace mc {

class ToggleCommand : public Command
{
public:
    ToggleCommand()
        : Command("toggle", "toggle <module>", "enable or disable a module")
    {
        addAlias("t");
    }

    void execute(const std::vector<std::string>& args) override
    {
        if (args.empty())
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

        m->toggle();
        commands::reply(commands::tag() + "§b" + m->name() +
            (m->enabled() ? " §fenabled." : " §fdisabled."));
    }
};

MC_REGISTER_COMMAND(ToggleCommand);

}
