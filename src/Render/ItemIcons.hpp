#pragma once

#include <filesystem>

namespace mc::itemicons {

// Loads the item's standalone PNG from the active Bedrock resource-pack stack
// and returns a cached D3D11 SRV suitable for ImGui::AddImage.
void* srv(int legacyItemId, int metadata = 0);
std::filesystem::path resourceFile(const std::filesystem::path& relativePath);
void unloadAll();

} // namespace mc::itemicons
