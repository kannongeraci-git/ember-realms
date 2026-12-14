#include "ember/FileSystem.h"
#include "ember/Log.h"

#include <SDL.h>

#include <fstream>
#include <set>
#include <unordered_map>

namespace ember::fs {

namespace {

struct EmbeddedFile {
    const std::uint8_t* data;
    std::size_t size;
};

std::unordered_map<std::string, EmbeddedFile>& Registry() {
    static std::unordered_map<std::string, EmbeddedFile> registry;
    return registry;
}

// Normalises "assets\\textures\\a.png" and "./assets/textures/a.png" to "assets/textures/a.png".
std::string Normalise(std::string_view path) {
    std::string out(path);
    for (char& c : out)
        if (c == '\\') c = '/';
    while (out.starts_with("./")) out.erase(0, 2);
    return out;
}

// UTF-8 string -> path (so non-ASCII Windows user names work).
std::filesystem::path Utf8Path(std::string_view s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

} // namespace

const std::filesystem::path& ExecutableDir() {
    static const std::filesystem::path dir = [] {
        std::filesystem::path result = std::filesystem::current_path();
        if (char* base = SDL_GetBasePath()) {
            result = Utf8Path(base);
            SDL_free(base);
        }
        return result;
    }();
    return dir;
}

std::optional<std::filesystem::path> FindOnDisk(const std::filesystem::path& relative) {
    std::error_code ec;
    if (relative.is_absolute()) {
        if (std::filesystem::is_regular_file(relative, ec)) return relative;
        return std::nullopt;
    }
    for (const auto& root : {ExecutableDir(), std::filesystem::current_path(ec)}) {
        auto candidate = root / relative;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return std::nullopt;
}

bool Exists(std::string_view assetPath) {
    return FindOnDisk(Utf8Path(assetPath)).has_value() || Registry().contains(Normalise(assetPath));
}

std::optional<std::vector<std::uint8_t>> ReadBytes(std::string_view assetPath) {
    if (auto disk = FindOnDisk(Utf8Path(assetPath))) {
        std::ifstream file(*disk, std::ios::binary | std::ios::ate);
        if (file) {
            const auto size = static_cast<std::size_t>(file.tellg());
            std::vector<std::uint8_t> bytes(size);
            file.seekg(0);
            file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size));
            return bytes;
        }
    }
    if (auto it = Registry().find(Normalise(assetPath)); it != Registry().end())
        return std::vector<std::uint8_t>(it->second.data, it->second.data + it->second.size);

    EMBER_ERROR("File not found (disk or embedded): {}", assetPath);
    return std::nullopt;
}

std::optional<std::string> ReadText(std::string_view assetPath) {
    auto bytes = ReadBytes(assetPath);
    if (!bytes) return std::nullopt;
    return std::string(bytes->begin(), bytes->end());
}

void RegisterEmbedded(std::string assetPath, const std::uint8_t* data, std::size_t size) {
    Registry()[Normalise(assetPath)] = {data, size};
}

std::size_t EmbeddedCount() { return Registry().size(); }

std::vector<std::string> List(std::string_view prefix) {
    std::set<std::string> found;
    for (const auto& [path, file] : Registry())
        if (path.starts_with(prefix)) found.insert(path);

    // Disk: walk the top folder of the prefix ("assets/", "samples/", "saves/") next to the exe.
    const std::string normal = Normalise(prefix);
    const std::string top = normal.substr(0, normal.find('/'));
    std::error_code ec;
    const auto root = ExecutableDir() / Utf8Path(top);
    if (!top.empty() && std::filesystem::is_directory(root, ec)) {
        for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
             it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) continue;
            const auto rel = std::filesystem::relative(it->path(), ExecutableDir(), ec).generic_u8string();
            std::string path(rel.begin(), rel.end());
            if (path.starts_with(normal)) found.insert(path);
        }
    }
    return {found.begin(), found.end()};
}

} // namespace ember::fs
