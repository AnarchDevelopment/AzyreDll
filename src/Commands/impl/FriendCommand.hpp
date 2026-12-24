#pragma once

#include "Commands/Command.hpp"

#include "Features/Friends.hpp"

namespace mc {

class FriendCommand : public Command
{
public:
    FriendCommand()
        : Command("friend", "friend <add|list|remove> [player]", "manage your friends list")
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

        // El nombre puede llevar espacios: se une el resto de los argumentos.
        std::string player;
        for (size_t i = 1; i < args.size(); ++i)
        {
            if (!player.empty())
                player += ' ';
            player += args[i];
        }

        if (sub == "add")
        {
            if (player.empty())
            {
                usageError();
                return;
            }
            if (friends::isFriend(player))
            {
                commands::reply(commands::tag() + "§b" + player + "§c is already on your friends list.");
                return;
            }
            friends::toggle(player);
            config::saveAll();
            commands::reply(commands::tag() + "§b" + player + "§f was added to your friends list.");
        }
        else if (sub == "remove" || sub == "rem" || sub == "del")
        {
            if (player.empty())
            {
                usageError();
                return;
            }
            if (!friends::isFriend(player))
            {
                commands::reply(commands::tag() + "§b" + player + "§c isn't on your friends list.");
                return;
            }
            friends::toggle(player);
            config::saveAll();
            commands::reply(commands::tag() + "§b" + player + "§f was removed from your friends list.");
        }
        else if (sub == "list")
        {
            auto& fl = friends::list();
            if (fl.empty())
            {
                commands::reply(commands::tag() + "§7Your friends list is empty.");
                return;
            }
            commands::reply(commands::tag() + "§fFriends:");
            for (const auto& n : fl)
                commands::replyUnprefixed("§b* " + n);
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

MC_REGISTER_COMMAND(FriendCommand);

}
