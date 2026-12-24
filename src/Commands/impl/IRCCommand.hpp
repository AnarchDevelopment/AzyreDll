#pragma once

#include "Commands/Command.hpp"
#include "Networking/IRC/IRC.hpp"
#include "SDK/Core/Game.hpp"

namespace mc {

// .irc {message} - sends a message to the IRC channel (#aegleggeneral).
class IRCCommand : public Command
{
public:
    IRCCommand()
        : Command("irc", "irc <message|reconnect>", "chat in IRC or reconnect to the channel")
    {
        addAlias("i");
    }

    void execute(const std::vector<std::string>& args) override
    {
        // .irc reconnect - reconnects to the channel.
        if (!args.empty() && commands::toLower(args[0]) == "reconnect")
        {
            irc::stop();
            irc::start(gameNick());
            commands::reply(commands::tag() + "§fReconnecting to IRC...");
            return;
        }

        if (args.empty())
        {
            commands::reply(commands::tag() + "§cUsage: §f" + commands::prefix() +
                           "irc <message> §7or §f" + commands::prefix() + "irc reconnect");
            return;
        }

        // Reunir el mensaje (los espacios son parte del texto).
        std::string message;
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (i > 0)
                message += ' ';
            message += args[i];
        }

        if (!irc::send(message))
        {
            commands::reply(commands::tag() + "§cIRC isn't connected yet. Use §f" +
                           commands::prefix() + "irc reconnect§c to try again.");
            return;
        }

        // Eco local con el mismo formato que los mensajes entrantes, con
        // (me) para distinguir que es tuyo.
        commands::reply("§8[IRC] §d(me) " + gameNick() + "§7: §f" + message);
    }

private:
    static std::string gameNick()
    {
        Game& game = Game::get();
        if (game.localFound())
            return game.localPlayer().name();
        return "azyre";
    }
};

MC_REGISTER_COMMAND(IRCCommand);

}
