#pragma once

#include "PlayScreenData.hpp"

#include <filesystem>

namespace mc::ui::detail
{
bool readLevelDatSettings(const std::filesystem::path& path,
                          LocalWorldSettings& settings);
bool writeLevelDatSettings(const std::filesystem::path& path,
                           const LocalWorldSettings& settings);
}
