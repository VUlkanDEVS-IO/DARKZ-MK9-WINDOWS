#include "graphics/gxm_shader_database.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

bool Write(const std::filesystem::path& path, const std::string& value) {
    std::ofstream out(path, std::ios::binary);
    out << value;
    return static_cast<bool>(out);
}

} // namespace

int main() {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "darkz-gxm-shader-db-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    if (ec) return 1;

    constexpr char vertex_hash[] =
        "1111111111111111111111111111111111111111111111111111111111111111";
    constexpr char vertex_original[] =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    constexpr char fragment_hash[] =
        "2222222222222222222222222222222222222222222222222222222222222222";

    const std::string vertex_file = std::string(vertex_hash) + ".vert";
    const std::string fragment_file = std::string(fragment_hash) + ".frag";
    const std::string vertex_source =
        "#version 100\nprecision mediump float;\n"
        "attribute vec4 Position;\nvoid main(){gl_Position=Position;}\n";
    const std::string fragment_source =
        "#version 100\nprecision mediump float;\n"
        "void main(){gl_FragColor=vec4(1.0);}\n";

    if (!Write(root / vertex_file, vertex_source) ||
        !Write(root / fragment_file, fragment_source)) return 2;

    const std::string index =
        std::string("{\"schema\":1,\"programs\":{") +
        "\"" + vertex_hash + "\":{\"stage\":\"vertex\",\"file\":\"" +
        vertex_file + "\",\"sha256\":\"" + vertex_hash +
        "\",\"original_sha256\":[\"" + vertex_original + "\"]}," +
        "\"" + fragment_hash + "\":{\"stage\":\"fragment\",\"file\":\"" +
        fragment_file + "\",\"sha256\":\"" + fragment_hash +
        "\",\"original_sha256\":[]}}}";
    if (!Write(root / "index.json", index)) return 3;

    darkz::graphics::GxmShaderDatabase database;
    std::string error;
    if (!database.Load(root / "index.json", error)) {
        std::cerr << error << '\n';
        return 4;
    }
    if (database.ProgramCount() != 2 || database.OriginalHashCount() != 1) return 5;

    const auto* normalized = database.Find(vertex_hash, "vertex");
    const auto* original = database.Find(vertex_original, "vertex");
    if (!normalized || !original || normalized != original ||
        database.Find(vertex_hash, "fragment") != nullptr) return 6;

    std::string source;
    if (!database.ReadShader(vertex_hash, "vertex", source, error) ||
        source != vertex_source) {
        std::cerr << error << '\n';
        return 7;
    }
    if (!database.ReadShader(fragment_hash, "fragment", source, error) ||
        source != fragment_source) return 8;

    // A malformed relative path is rejected before any file is opened.
    const std::string traversal_index =
        std::string("{\"schema\":1,\"programs\":{\"") + vertex_hash +
        "\":{\"stage\":\"vertex\",\"file\":\"../outside.vert\",\"sha256\":\"" +
        vertex_hash + "\",\"original_sha256\":[]}}}";
    if (!Write(root / "traversal.json", traversal_index)) return 9;
    darkz::graphics::GxmShaderDatabase traversal;
    if (traversal.Load(root / "traversal.json", error)) return 10;

    fs::remove_all(root, ec);
    std::cout << "normalized and original shader hashes: passed\n"
              << "stage checks and source loading: passed\n"
              << "shader path validation: passed\n";
    return 0;
}
