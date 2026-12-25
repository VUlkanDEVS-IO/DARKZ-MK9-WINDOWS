#include "asset_stream.hpp"

#include <limits>

namespace darkz::assets {

AssetStream::AssetStream(std::filesystem::path root)
    : root_(std::filesystem::weakly_canonical(std::move(root))) {}

bool AssetStream::is_safe_relative_path(const std::filesystem::path& path) noexcept {
    if (path.empty() || path.is_absolute() || path.has_root_name() || path.has_root_directory())
        return false;
    for (const auto& part : path) {
        if (part == "..") return false;
    }
    return true;
}

bool AssetStream::read(const std::filesystem::path& relative_path,
                       std::uint64_t offset, std::size_t length,
                       std::vector<std::byte>& output, std::string& error) const {
    output.clear();
    if (!is_safe_relative_path(relative_path)) {
        error = "Asset path must be relative and cannot traverse parent directories.";
        return false;
    }
    if (length > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        error = "Requested asset range is too large.";
        return false;
    }

    const auto candidate = std::filesystem::weakly_canonical(root_ / relative_path);
    auto root_it = root_.begin();
    auto candidate_it = candidate.begin();
    for (; root_it != root_.end() && candidate_it != candidate.end(); ++root_it, ++candidate_it) {
        if (*root_it != *candidate_it) {
            error = "Resolved asset path escapes the configured data directory.";
            return false;
        }
    }
    if (root_it != root_.end()) {
        error = "Resolved asset path escapes the configured data directory.";
        return false;
    }

    std::ifstream file(candidate, std::ios::binary);
    if (!file) { error = "Unable to open asset: " + relative_path.string(); return false; }
    file.seekg(0, std::ios::end);
    const auto end = file.tellg();
    if (end < 0 || offset > static_cast<std::uint64_t>(end) ||
        length > static_cast<std::uint64_t>(end) - offset) {
        error = "Requested asset range is outside the file.";
        return false;
    }
    file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    output.resize(length);
    if (length != 0) {
        file.read(reinterpret_cast<char*>(output.data()), static_cast<std::streamsize>(length));
        if (!file) { output.clear(); error = "Short read while streaming asset."; return false; }
    }
    return true;
}

} // namespace darkz::assets
