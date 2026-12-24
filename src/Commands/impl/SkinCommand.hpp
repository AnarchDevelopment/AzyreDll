#pragma once

#include "Commands/Command.hpp"

#include "Modules/ModuleManager.hpp"
#include "Modules/impl/Misc/SkinStealer/SkinStealer.hpp"

namespace mc {

class SkinCommand final : public Command
{
public:
    SkinCommand()
        : Command("skin", "skin steal <player|all>",
                  "save a loaded player's skin as a PNG")
    {
    }

    void execute(const std::vector<std::string>& args) override
    {
        if (args.size() < 2 || commands::toLower(args[0]) != "steal")
        {
            usageError();
            return;
        }

        auto* stealer = dynamic_cast<SkinStealer*>(ModuleManager::get().find("SkinStealer"));
        if (!stealer)
        {
            commands::reply(commands::tag() + "§cSkinStealer isn't available right now.");
            return;
        }

        if (commands::toLower(args[1]) == "all")
        {
            const auto [saved, failed] = stealer->saveAll();
            commands::reply(commands::tag() + "§fSaved §b" + std::to_string(saved) +
                            "§f skin(s); §c" + std::to_string(failed) +
                            "§f failed. Files are in §bAzyre\\Skins§f.");
            return;
        }

        std::string playerName;
        for (size_t i = 1; i < args.size(); ++i)
        {
            if (!playerName.empty())
                playerName += ' ';
            playerName += args[i];
        }

        std::string savedPath;
        const int result = stealer->savePlayer(playerName, savedPath);
        if (result > 0)
            commands::reply(commands::tag() + "§fSaved §b" + playerName +
                            "§f's skin to §bAzyre\\Skins§f.");
        else if (result == 0)
            commands::reply(commands::tag() + "§cCouldn't find §f" + playerName +
                            "§c in the current world.");
        else
            commands::reply(commands::tag() + "§cCouldn't read or save §f" +
                            playerName + "§c's skin.");
    }

private:
    void usageError()
    {
        commands::reply(commands::tag() + "§cUsage: §f" + commands::prefix() + usage());
    }
};

MC_REGISTER_COMMAND(SkinCommand);

} // namespace mc
