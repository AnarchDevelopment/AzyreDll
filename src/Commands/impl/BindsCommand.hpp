#pragma once

#include "Commands/Command.hpp"

#include "Input/KeyNames.hpp"
#include "Modules/ModuleManager.hpp"

namespace mc {

class BindsCommand : public Command
{
public:
    BindsCommand()
        : Command("binds", "binds", "show all module keybinds")
    {
    }

    void execute(const std::vector<std::string>&) override
    {
        bool any = false;
        for (auto& m : ModuleManager::get().all())
        {
            int k = m->keybind();
            if (k <= 0)
                continue;
            if (!any)
            {
                commands::reply(commands::tag() + "§fModule keybinds:");
                any = true;
            }
            commands::replyUnprefixed("§b" + m->name() + " §8-> §f" + input::keyName(k));
        }

        if (!any)
            commands::reply(commands::tag() + "§7No module keybinds are set yet.");
    }
};

MC_REGISTER_COMMAND(BindsCommand);

}
