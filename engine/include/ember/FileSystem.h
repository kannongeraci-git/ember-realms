#pragma once
// Virtual file system.
//
// Every asset path ("assets/textures/crate.png") is looked up in this order:
//   1. on disk, next to the executable
//   2. on disk, relative to the current working directory
//   3. in the embedded-file registry (files baked into the .exe at build time)
//
// So a shipped .exe runs on its own, yet dropping an edited file into assets/
// overrides the baked-in copy without recompiling.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ember::fs {

// Directory that holds the running executable.
const std::filesystem::path& ExecutableDir();

// Disk path for an asset if it exists on disk, otherwise empty.
std::optional<std::filesystem::path> FindOnDisk(const std::filesystem::path& relative);

// True if the asset exists on disk or in the embedded registry.
bool Exists(std::string_view assetPath);

std::optional<std::vector<std::uint8_t>> ReadBytes(std::string_view assetPath);
std::optional<std::string> ReadText(std::string_view assetPath);

// Registers a file baked into the executable. The data must outlive the program
// (generated code stores it in static arrays).
// Every asset path whose path starts with `prefix` (e.g. "assets/"): embedded files plus files on
// disk next to the executable, merged and sorted. Used by the editor's asset browser.
std::vector<std::string> List(std::string_view prefix);

void RegisterEmbedded(std::string assetPath, const std::uint8_t* data, std::size_t size);
std::size_t EmbeddedCount();

} // namespace ember::fs
