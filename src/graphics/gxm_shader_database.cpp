#include "graphics/gxm_shader_database.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

namespace darkz::graphics {
namespace {

using Json = nlohmann::json;
constexpr std::uintmax_t MaximumIndexBytes = 64u * 1024u * 1024u;
constexpr std::uintmax_t MaximumShaderBytes = 4u * 1024u * 1024u;

std::string LowerAscii(std::string_view input) {
    std::string output(input);
    std::transform(output.begin(), output.end(), output.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return output;
}

bool IsContainedPath(const std::filesystem::path& root,
                     const std::filesystem::path& candidate) {
    auto r = root.begin();
    auto c = candidate.begin();
    for (; r != root.end() && c != candidate.end(); ++r, ++c) {
        if (*r != *c) return false;
    }
    return r == root.end();
}

} // namespace

bool GxmShaderDatabase::IsSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') ||
               (c >= 'a' && c <= 'f') ||
               (c >= 'A' && c <= 'F');
    });
}

bool GxmShaderDatabase::IsShaderSource(std::string_view source) noexcept {
    if (source.empty() || source.size() > MaximumShaderBytes) return false;
    const auto has_version = source.find("#version 100") != std::string_view::npos;
    const auto has_main = source.find("void main") != std::string_view::npos;
    const auto has_end = source.find('}') != std::string_view::npos;
    return has_version && has_main && has_end;
}

void GxmShaderDatabase::Clear() noexcept {
    root_.clear();
    programs_.clear();
    original_hashes_.clear();
}

bool GxmShaderDatabase::Load(const std::filesystem::path& index_file,
                             std::string& error) {
    Clear();
    error.clear();

    std::error_code ec;
    const auto index_size = std::filesystem::file_size(index_file, ec);
    if (ec || index_size == 0 || index_size > MaximumIndexBytes) {
        error = "Shader index is missing, empty, or larger than the 64 MiB safety limit.";
        return false;
    }

    std::ifstream input(index_file, std::ios::binary);
    if (!input) {
        error = "Unable to open shader index: " + index_file.string();
        return false;
    }

    Json document;
    try {
        input >> document;
    } catch (const std::exception& ex) {
        error = std::string("Invalid shader index JSON: ") + ex.what();
        return false;
    }

    if (!document.is_object() || document.value("schema", 0) != 1 ||
        !document.contains("programs") || !document["programs"].is_object()) {
        error = "Unsupported shader index schema or missing programs object.";
        return false;
    }

    const auto root = std::filesystem::weakly_canonical(index_file.parent_path(), ec);
    if (ec) {
        error = "Unable to resolve shader directory.";
        return false;
    }

    std::unordered_map<std::string, GxmShaderProgram> programs;
    std::unordered_map<std::string, std::string> aliases;

    for (auto it = document["programs"].begin();
         it != document["programs"].end(); ++it) {
        if (!it.value().is_object() || !IsSha256(it.key())) {
            error = "Shader index contains an invalid program key or record.";
            return false;
        }

        const auto& record = it.value();
        const auto stage_it = record.find("stage");
        const auto file_it = record.find("file");
        const auto sha_it = record.find("sha256");
        if (stage_it == record.end() || !stage_it->is_string() ||
            file_it == record.end() || !file_it->is_string() ||
            sha_it == record.end() || !sha_it->is_string()) {
            error = "Shader record is missing stage, file, or SHA-256 metadata.";
            return false;
        }

        GxmShaderProgram program;
        program.hash = LowerAscii(it.key());
        program.stage = stage_it->get<std::string>();
        program.file = file_it->get<std::string>();
        program.sha256 = LowerAscii(sha_it->get<std::string>());

        const auto extension = program.stage == "vertex" ? ".vert" :
                               program.stage == "fragment" ? ".frag" : "";
        if (extension[0] == '\0' || !IsSha256(program.sha256) ||
            program.file != program.hash + extension) {
            error = "Shader record has invalid stage, filename, or file digest.";
            return false;
        }

        if (record.contains("original_sha256")) {
            const auto& originals = record["original_sha256"];
            if (!originals.is_array()) {
                error = "original_sha256 must be an array.";
                return false;
            }
            for (const auto& original : originals) {
                if (!original.is_string()) {
                    error = "original_sha256 contains a non-string value.";
                    return false;
                }
                const auto alias = LowerAscii(original.get<std::string>());
                if (!IsSha256(alias)) {
                    error = "original_sha256 contains an invalid digest.";
                    return false;
                }
                const auto [alias_it, inserted] = aliases.emplace(alias, program.hash);
                if (!inserted && alias_it->second != program.hash) {
                    error = "The shader index has an ambiguous original-hash alias.";
                    return false;
                }
                program.original_hashes.push_back(alias);
            }
        }

        if (!programs.emplace(program.hash, std::move(program)).second) {
            error = "The shader index contains duplicate normalized shader hashes.";
            return false;
        }
    }

    if (programs.empty()) {
        error = "The shader index contains no programs.";
        return false;
    }

    root_ = root;
    programs_ = std::move(programs);
    original_hashes_ = std::move(aliases);
    return true;
}

const GxmShaderProgram* GxmShaderDatabase::Find(
    std::string_view hash, std::string_view expected_stage) const noexcept {
    if (!IsSha256(hash)) return nullptr;
    const auto normalized = LowerAscii(hash);
    auto it = programs_.find(normalized);
    if (it == programs_.end()) {
        const auto alias = original_hashes_.find(normalized);
        if (alias == original_hashes_.end()) return nullptr;
        it = programs_.find(alias->second);
    }
    if (it == programs_.end()) return nullptr;
    if (!expected_stage.empty() && it->second.stage != expected_stage) return nullptr;
    return &it->second;
}

bool GxmShaderDatabase::ReadShader(std::string_view hash,
                                   std::string_view expected_stage,
                                   std::string& source,
                                   std::string& error) const {
    source.clear();
    error.clear();

    const auto* program = Find(hash, expected_stage);
    if (!program) {
        error = "No shader entry matches the supplied normalized/original hash and stage.";
        return false;
    }

    std::error_code ec;
    const auto file = root_ / program->file;
    const auto resolved = std::filesystem::weakly_canonical(file, ec);
    if (ec || !IsContainedPath(root_, resolved)) {
        error = "Shader path escapes the installed shader directory.";
        return false;
    }

    const auto size = std::filesystem::file_size(resolved, ec);
    if (ec || size == 0 || size > MaximumShaderBytes) {
        error = "Shader source is missing, empty, or exceeds the 4 MiB safety limit.";
        return false;
    }

    std::ifstream input(resolved, std::ios::binary);
    if (!input) {
        error = "Unable to open shader source: " + resolved.string();
        return false;
    }
    source.assign(std::istreambuf_iterator<char>(input),
                  std::istreambuf_iterator<char>());
    if (!IsShaderSource(source)) {
        source.clear();
        error = "Shader source is not a valid-looking GLSL ES 1.00 program.";
        return false;
    }
    return true;
}

} // namespace darkz::graphics
