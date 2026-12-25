#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace darkz::graphics {

struct GxmShaderProgram {
    std::string hash;
    std::string stage;
    std::string file;
    std::string sha256;
    std::vector<std::string> original_hashes;
};

// Reads the game's pre-converted Vita GXP -> ESSL100 shader catalogue.
// Keys are the exact normalized 64-character hashes emitted by the NextOS
// GXM runtime. Original hashes are retained as aliases where available.
class GxmShaderDatabase final {
public:
    bool Load(const std::filesystem::path& index_file, std::string& error);
    void Clear() noexcept;

    const GxmShaderProgram* Find(std::string_view hash,
                                 std::string_view expected_stage = {}) const noexcept;
    bool ReadShader(std::string_view hash, std::string_view expected_stage,
                    std::string& source, std::string& error) const;

    std::size_t ProgramCount() const noexcept { return programs_.size(); }
    std::size_t OriginalHashCount() const noexcept { return original_hashes_.size(); }
    const std::filesystem::path& Root() const noexcept { return root_; }

private:
    static bool IsSha256(std::string_view value) noexcept;
    static bool IsShaderSource(std::string_view source) noexcept;

    std::filesystem::path root_;
    std::unordered_map<std::string, GxmShaderProgram> programs_;
    std::unordered_map<std::string, std::string> original_hashes_;
};

} // namespace darkz::graphics
