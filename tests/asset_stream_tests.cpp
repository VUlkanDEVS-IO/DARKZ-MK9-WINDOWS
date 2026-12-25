#include "assets/asset_stream.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main() {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "darkz_asset_stream_test";
    fs::create_directories(root);
    const auto file = root / "sample.bin";
    {
        std::ofstream out(file, std::ios::binary);
        out << "0123456789";
    }

    darkz::assets::AssetStream assets(root);
    std::vector<std::byte> bytes;
    std::string error;
    if (!assets.read("sample.bin", 3, 4, bytes, error) || bytes.size() != 4 ||
        std::to_integer<char>(bytes[0]) != '3' || std::to_integer<char>(bytes[3]) != '6') {
        std::cerr << "Range streaming failed: " << error << '\n';
        fs::remove_all(root);
        return 1;
    }
    if (assets.read("../outside.bin", 0, 1, bytes, error)) {
        std::cerr << "Path traversal was not rejected.\n";
        fs::remove_all(root);
        return 1;
    }
    if (assets.read("sample.bin", 8, 4, bytes, error)) {
        std::cerr << "Out-of-range read was not rejected.\n";
        fs::remove_all(root);
        return 1;
    }
    fs::remove_all(root);
    std::cout << "Asset streaming tests passed.\n";
    return 0;
}
