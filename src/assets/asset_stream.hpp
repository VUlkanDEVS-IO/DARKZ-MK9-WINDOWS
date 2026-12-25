#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace darkz::assets {

// Reads individual asset ranges on demand; it never preloads the complete game archive.
class AssetStream {
public:
    explicit AssetStream(std::filesystem::path root);

    bool read(const std::filesystem::path& relative_path,
              std::uint64_t offset, std::size_t length,
              std::vector<std::byte>& output, std::string& error) const;

    static bool is_safe_relative_path(const std::filesystem::path& path) noexcept;

private:
    std::filesystem::path root_;
};

} // namespace darkz::assets
