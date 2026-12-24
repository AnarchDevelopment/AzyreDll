#include "PlayScreenData.hpp"
#include "BedrockLevelDat.hpp"

#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"
#include "SDK/Engine/VTable/VTables.hpp"
#include "SDK/UI/MainMenuActions.hpp"

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace mc::ui
{
namespace
{
constexpr uintptr_t kControllerData = 0x350;
constexpr uintptr_t kLocalWorldBegin = 0x50;
constexpr uintptr_t kLocalWorldEnd = 0x58;
constexpr uintptr_t kWorldEntryStride = 0x108;
constexpr uintptr_t kWorldEntryName = 0x48;
constexpr size_t kMaxWorldEntries = 512;
constexpr uintptr_t kNetworkEntryStride = 0x2F0;
namespace fs = std::filesystem;

struct VectorRange
{
    uintptr_t begin;
    uintptr_t end;
};

VectorRange networkRange(uintptr_t model, NetworkWorldGroup group)
{
    uintptr_t beginOffset = 0;
    uintptr_t endOffset = 0;
    switch (group)
    {
    case NetworkWorldGroup::Lan: beginOffset = 0x80; endOffset = 0x88; break;
    case NetworkWorldGroup::SavedServers: beginOffset = 0x68; endOffset = 0x70; break;
    case NetworkWorldGroup::Friends: beginOffset = 0x98; endOffset = 0xA0; break;
    default: return {};
    }

    VectorRange range{};
    if (!mem::rawRead(&range.begin, model + beginOffset, sizeof(range.begin)) ||
        !mem::rawRead(&range.end, model + endOffset, sizeof(range.end)) ||
        !range.begin || range.end < range.begin ||
        (range.end - range.begin) % kNetworkEntryStride != 0 ||
        (range.end - range.begin) / kNetworkEntryStride > kMaxWorldEntries ||
        !mem::isReadable(range.begin, range.end - range.begin))
        return {};
    return range;
}

uintptr_t worldModel()
{
    const uintptr_t controller = mainmenu::playScreenController();
    if (!controller ||
        !mem::isReadable(controller, kControllerData + sizeof(uintptr_t)) ||
        mem::read<uintptr_t>(controller) != mem::resolve(vt::PlayScreenController))
        return 0;

    const uintptr_t model = mem::read<uintptr_t>(controller + kControllerData);
    if (!model || !mem::isReadable(model + kLocalWorldEnd, sizeof(uintptr_t)) ||
        !mem::isReadable(model, sizeof(uintptr_t)) ||
        mem::read<uintptr_t>(model) != mem::resolve(vt::PlayScreenModel))
        return 0;
    return model;
}

std::string trimLine(std::string line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == '\0'))
        line.pop_back();
    return line;
}

std::string readUtf8File(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

std::string readWorldName(const fs::path& worldFolder)
{
    return trimLine(readUtf8File(worldFolder / L"levelname.txt"));
}

struct DataDirectory
{
    fs::path minecraftpe;
    int score = 0;
    int versionScore = 0;
};

std::map<int, fs::path> g_worldFoldersByIndex;

std::vector<std::string> loadedWorldNames()
{
    std::vector<std::string> names;
    for (const auto& world : localWorlds())
        names.push_back(world.name);
    return names;
}

std::vector<std::string> loadedServerNames()
{
    std::vector<std::string> names;
    for (const auto& server : networkWorlds(NetworkWorldGroup::SavedServers))
        names.push_back(server.name);
    return names;
}

fs::path resolveMinecraftPeDirectory()
{
    wchar_t appData[MAX_PATH]{};
    const DWORD appDataLength = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (!appDataLength || appDataLength >= MAX_PATH)
        return {};
    const fs::path base = fs::path(appData) / L".minecraft_bedrock";
    if (!fs::exists(base))
        return {};

    wchar_t executable[MAX_PATH]{};
    const DWORD exeLength = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    std::wstring versionHint;
    if (exeLength && exeLength < MAX_PATH)
    {
        const fs::path exeParent = fs::path(executable).parent_path();
        auto parentName = exeParent.filename().wstring();
        if (parentName.size() > 2 && parentName.ends_with(L".0"))
            parentName.resize(parentName.size() - 2);
        if (parentName.find(L'.') != std::wstring::npos)
            versionHint = std::move(parentName);
    }

    const auto worlds = loadedWorldNames();
    const auto servers = loadedServerNames();
    std::vector<DataDirectory> candidates;
    std::error_code ec;
    fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end;
    for (; it != end; it.increment(ec))
    {
        if (ec) { ec.clear(); continue; }
        if (!it->is_directory(ec) || it->path().filename() != L"minecraftpe")
            continue;
        const fs::path directory = it->path();
        if (!fs::exists(directory / L"minecraftWorlds") &&
            !fs::exists(directory / L"external_servers.txt"))
            continue;

        DataDirectory candidate;
        candidate.minecraftpe = directory;
        if (!versionHint.empty() &&
            directory.native().find(versionHint) != std::wstring::npos)
            candidate.versionScore = 1;

        const fs::path serverFile = directory / L"external_servers.txt";
        if (fs::exists(serverFile))
        {
            std::istringstream lines(readUtf8File(serverFile));
            std::string line;
            while (std::getline(lines, line))
            {
                const size_t first = line.find(':');
                const size_t second = first == std::string::npos ? first : line.find(':', first + 1);
                if (first == std::string::npos || second == std::string::npos)
                    continue;
                const std::string name = line.substr(first + 1, second - first - 1);
                if (std::find(servers.begin(), servers.end(), name) != servers.end())
                    ++candidate.score;
            }
        }

        const fs::path worldDirectory = directory / L"minecraftWorlds";
        if (fs::exists(worldDirectory))
        {
            for (const auto& worldDir : fs::directory_iterator(worldDirectory, ec))
            {
                if (ec) { ec.clear(); break; }
                if (!worldDir.is_directory(ec))
                    continue;
                const std::string diskName = readWorldName(worldDir.path());
                if (!diskName.empty() &&
                    std::find(worlds.begin(), worlds.end(), diskName) != worlds.end())
                    candidate.score += 2;
            }
        }
        candidates.push_back(std::move(candidate));
    }

    if (candidates.empty())
        return {};
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b)
    {
        return a.score != b.score ? a.score > b.score : a.versionScore > b.versionScore;
    });
    if (candidates.size() > 1 && candidates[0].score == candidates[1].score &&
        candidates[0].versionScore == candidates[1].versionScore)
        return {};
    return candidates.front().minecraftpe;
}

fs::path locateWorldFolder(int index, const fs::path& dataDirectory)
{
    const auto cached = g_worldFoldersByIndex.find(index);
    if (cached != g_worldFoldersByIndex.end() && fs::exists(cached->second))
        return cached->second;
    const auto worlds = localWorlds();
    const auto item = std::find_if(worlds.begin(), worlds.end(),
        [index](const auto& world) { return world.index == index; });
    if (item == worlds.end() || dataDirectory.empty())
        return {};

    const fs::path root = dataDirectory / L"minecraftWorlds";
    std::vector<fs::path> matches;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec))
    {
        if (ec) break;
        if (entry.is_directory(ec) && readWorldName(entry.path()) == item->name)
            matches.push_back(entry.path());
    }
    if (matches.size() != 1)
        return {};
    g_worldFoldersByIndex[index] = matches.front();
    return matches.front();
}
}

std::vector<LocalWorldEntry> localWorlds()
{
    std::vector<LocalWorldEntry> out;
    const uintptr_t model = worldModel();
    if (!model)
        return out;

    uintptr_t begin = 0;
    uintptr_t end = 0;
    if (!mem::rawRead(&begin, model + kLocalWorldBegin, sizeof(begin)) ||
        !mem::rawRead(&end, model + kLocalWorldEnd, sizeof(end)) ||
        !begin || end < begin || (end - begin) % kWorldEntryStride != 0)
        return out;

    const size_t count = (end - begin) / kWorldEntryStride;
    if (count > kMaxWorldEntries ||
        !mem::isReadable(begin, count * kWorldEntryStride))
        return out;

    out.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        const uintptr_t entry = begin + i * kWorldEntryStride;
        std::string name = mem::readString(entry + kWorldEntryName);
        if (name.empty())
            continue;
        out.push_back({static_cast<int>(i), std::move(name)});
    }
    return out;
}

bool openLocalWorld(int index)
{
    const uintptr_t model = worldModel();
    if (!model || index < 0)
        return false;

    uintptr_t begin = mem::read<uintptr_t>(model + kLocalWorldBegin);
    uintptr_t end = mem::read<uintptr_t>(model + kLocalWorldEnd);
    if (!begin || end < begin || (end - begin) % kWorldEntryStride != 0 ||
        static_cast<size_t>(index) >= (end - begin) / kWorldEntryStride)
        return false;

    __try
    {
        mainmenu::suspendPlayScreenOverlay();
        return mainmenu::invokePlaySelection(model, index, 0, 0);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        MC_LOG_ERROR("[StartMenu] native world activation raised an exception");
        return false;
    }
    return false;
}

bool editLocalWorld(int index)
{
    const uintptr_t model = worldModel();
    if (!model || index < 0)
        return false;

    const VectorRange worlds{
        mem::read<uintptr_t>(model + kLocalWorldBegin),
        mem::read<uintptr_t>(model + kLocalWorldEnd),
    };
    if (!worlds.begin || worlds.end < worlds.begin ||
        (worlds.end - worlds.begin) % kWorldEntryStride != 0 ||
        static_cast<size_t>(index) >= (worlds.end - worlds.begin) / kWorldEntryStride)
        return false;

    using EditFn = int(__fastcall*)(void*, int);
    auto function = reinterpret_cast<EditFn>(
        mem::resolve(off::fn::PlayScreenEditLocalWorld));
    if (!function || !mem::isReadable(reinterpret_cast<uintptr_t>(function), 8))
        return false;

    __try
    {
        mainmenu::suspendPlayScreenOverlay();
        function(reinterpret_cast<void*>(model), index);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        MC_LOG_ERROR("[StartMenu] native world editor raised an exception");
        return false;
    }
    return true;
}

bool renameLocalWorld(int index, const std::string& newName)
{
    if (newName.empty() || newName.size() > 64 ||
        newName.find_first_of("\r\n\0") != std::string::npos)
        return false;
    const fs::path dataDirectory = resolveMinecraftPeDirectory();
    const fs::path worldFolder = locateWorldFolder(index, dataDirectory);
    if (worldFolder.empty())
        return false;

    std::error_code ec;
    const fs::path worldRoot = fs::weakly_canonical(dataDirectory / L"minecraftWorlds", ec);
    const fs::path canonicalWorld = fs::weakly_canonical(worldFolder, ec);
    if (ec || canonicalWorld.parent_path() != worldRoot)
        return false;

    const fs::path target = canonicalWorld / L"levelname.txt";
    const fs::path temporary = canonicalWorld / L"levelname.txt.azyre.tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        file.write(newName.data(), static_cast<std::streamsize>(newName.size()));
        file.put('\n');
        if (!file)
        {
            fs::remove(temporary, ec);
            return false;
        }
    }
    return MoveFileExW(temporary.c_str(), target.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

bool readLocalWorldSettings(int index, LocalWorldSettings& settings)
{
    const fs::path dataDirectory = resolveMinecraftPeDirectory();
    const fs::path worldFolder = locateWorldFolder(index, dataDirectory);
    if (worldFolder.empty()) return false;
    return detail::readLevelDatSettings(worldFolder / L"level.dat", settings);
}

bool writeLocalWorldSettings(int index, const LocalWorldSettings& settings)
{
    const fs::path dataDirectory = resolveMinecraftPeDirectory();
    const fs::path worldFolder = locateWorldFolder(index, dataDirectory);
    if (worldFolder.empty()) return false;
    std::error_code ec;
    const fs::path worldRoot = fs::weakly_canonical(dataDirectory / L"minecraftWorlds", ec);
    const fs::path canonicalWorld = fs::weakly_canonical(worldFolder, ec);
    if (ec || canonicalWorld.parent_path() != worldRoot ||
        !fs::is_directory(canonicalWorld, ec))
        return false;
    return detail::writeLevelDatSettings(canonicalWorld / L"level.dat", settings);
}

bool deleteLocalWorld(int index)
{
    const fs::path dataDirectory = resolveMinecraftPeDirectory();
    const fs::path worldFolder = locateWorldFolder(index, dataDirectory);
    if (worldFolder.empty())
        return false;

    std::error_code ec;
    const fs::path worldRoot = fs::weakly_canonical(dataDirectory / L"minecraftWorlds", ec);
    const fs::path canonicalWorld = fs::weakly_canonical(worldFolder, ec);
    if (ec || canonicalWorld.parent_path() != worldRoot ||
        !fs::is_directory(canonicalWorld, ec))
        return false;
    fs::remove_all(canonicalWorld, ec);
    if (!ec)
        g_worldFoldersByIndex.erase(index);
    return !ec;
}

int networkWorldCount(NetworkWorldGroup group)
{
    const uintptr_t model = worldModel();
    if (!model)
        return 0;
    const VectorRange range = networkRange(model, group);
    if (!range.begin || range.end < range.begin)
        return 0;
    return static_cast<int>((range.end - range.begin) / kNetworkEntryStride);
}

std::vector<NetworkWorldEntry> networkWorlds(NetworkWorldGroup group)
{
    std::vector<NetworkWorldEntry> out;
    const uintptr_t model = worldModel();
    if (!model)
        return out;

    const VectorRange range = networkRange(model, group);
    if (!range.begin || range.end < range.begin)
        return out;

    const size_t count = (range.end - range.begin) / kNetworkEntryStride;
    out.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        const uintptr_t entry = range.begin + i * kNetworkEntryStride;
        NetworkWorldEntry world;
        world.index = static_cast<int>(i);
        // These std::string fields are the same fields used by the game's
        // network-list binding callbacks (header, detail and player count).
        world.players = mem::readString(entry + 0x08);
        world.details = mem::readString(entry + 0x28);
        world.name = mem::readString(entry + 0x48);
        world.version = mem::readString(entry + 0x88);
        if (world.name.empty() && world.details.empty())
            continue;
        out.push_back(std::move(world));
    }
    return out;
}

bool connectNetworkWorld(int index, NetworkWorldGroup group)
{
    const uintptr_t model = worldModel();
    if (!model || index < 0)
        return false;
    const VectorRange range = networkRange(model, group);
    if (!range.begin || range.end < range.begin ||
        static_cast<size_t>(index) >= (range.end - range.begin) / kNetworkEntryStride)
        return false;

    __try
    {
        mainmenu::suspendPlayScreenOverlay();
        return mainmenu::invokePlaySelection(model, index, 1,
                                              static_cast<int>(group));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        MC_LOG_ERROR("[StartMenu] native server activation raised an exception");
        return false;
    }
}

bool addExternalServer(const std::string& name, const std::string& address, int port)
{
    const auto invalid = [](const std::string& value)
    {
        return value.empty() || value.find_first_of(":\r\n") != std::string::npos;
    };
    if (invalid(name) || invalid(address) || name.size() > 64 || address.size() > 255 ||
        port < 1 || port > 65535)
        return false;

    const fs::path dataDirectory = resolveMinecraftPeDirectory();
    if (dataDirectory.empty())
        return false;
    const fs::path filePath = dataDirectory / L"external_servers.txt";
    std::string existing = readUtf8File(filePath);
    int nextId = 1;
    std::istringstream lines(existing);
    std::string line;
    while (std::getline(lines, line))
    {
        const size_t delimiter = line.find(':');
        if (delimiter == std::string::npos)
            continue;
        try { nextId = std::max(nextId, std::stoi(line.substr(0, delimiter)) + 1); }
        catch (...) {}
    }
    if (!existing.empty() && existing.back() != '\n')
        existing.push_back('\n');
    existing += std::to_string(nextId) + ':' + name + ':' + address + ':' +
        std::to_string(port) + "\n";

    const fs::path temporary = dataDirectory / L"external_servers.txt.azyre.tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        file.write(existing.data(), static_cast<std::streamsize>(existing.size()));
        if (!file)
        {
            std::error_code ec;
            fs::remove(temporary, ec);
            return false;
        }
    }
    std::error_code ec;
    return MoveFileExW(temporary.c_str(), filePath.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
}
