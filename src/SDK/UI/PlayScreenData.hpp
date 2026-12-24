#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mc::ui
{
struct LocalWorldEntry
{
    int index = -1;
    std::string name;
};

struct LocalWorldSettings
{
    int gameMode = 0; // 0 = Survival, 1 = Creative
    bool alwaysDay = false;
};

struct NetworkWorldEntry
{
    int index = -1;
    std::string name;
    std::string version;
    std::string details;
    std::string players;
};

enum class NetworkWorldGroup : int
{
    Lan = 1,
    Friends = 2,
    SavedServers = 3,
};

// Read-only view of the native PlayScreenController world model and its
// normal activation path. The game remains responsible for loading worlds.
std::vector<LocalWorldEntry> localWorlds();
bool openLocalWorld(int index);
bool editLocalWorld(int index);
bool renameLocalWorld(int index, const std::string& newName);
bool readLocalWorldSettings(int index, LocalWorldSettings& settings);
bool writeLocalWorldSettings(int index, const LocalWorldSettings& settings);
bool deleteLocalWorld(int index);
int networkWorldCount(NetworkWorldGroup group);
std::vector<NetworkWorldEntry> networkWorlds(NetworkWorldGroup group);
bool connectNetworkWorld(int index, NetworkWorldGroup group);
bool addExternalServer(const std::string& name, const std::string& address, int port);
}
