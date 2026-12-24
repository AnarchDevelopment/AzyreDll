#pragma once

#include "Commands/Command.hpp"

#include "Framework/Log.hpp"
#include "Scripting/Scripting.hpp"

namespace mc {

class ScriptCommand : public Command
{
public:
    ScriptCommand()
        : Command("script", "script <reload|remove|list> [name]", "manage Lua scripts")
    {
    }

    void execute(const std::vector<std::string>& args) override
    {
        if (args.empty())
        {
            usageError();
            return;
        }

        const std::string sub = commands::toLower(args[0]);

        if (sub == "reload")
        {
            scripts::reload();
            commands::reply(commands::tag() + "§fScripts reloaded.");
        }
        else if (sub == "list")
        {
            std::vector<scripts::ScriptInfo> all = scripts::list();
            if (all.empty())
            {
                commands::reply(commands::tag() + "§7No scripts are loaded.");
                return;
            }
            commands::reply(commands::tag() + "§fLoaded scripts:");
            for (const auto& s : all)
            {
                commands::replyUnprefixed("§b" + s.name +
                    (s.errored ? " §c- error" : " §a- ready"));
            }
        }
        else if (sub == "remove")
        {
            if (args.size() < 2)
            {
                usageError();
                return;
            }
            if (!scripts::remove(args[1]))
            {
                commands::reply(commands::tag() + "§cScript §f" + args[1] + "§c wasn't found.");
                return;
            }
            commands::reply(commands::tag() + "§fRemoved script §b" + args[1] + "§f.");
        }
        else
        {
            usageError();
        }
    }

private:
    void usageError()
    {
        commands::reply(commands::tag() + "§cUsage: §f" + commands::prefix() + usage());
    }
};

MC_REGISTER_COMMAND(ScriptCommand);

}
