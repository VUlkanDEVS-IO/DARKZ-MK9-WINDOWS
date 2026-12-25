#include "cpu/guest_memory.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_import_registry.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
std::vector<std::uint8_t> ReadFile(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: darkz_vita_module_probe <path-to-libc.suprx>\n";
        return 2;
    }
    const auto bytes = ReadFile(argv[1]);
    if (bytes.empty()) {
        std::cerr << "could not read Vita module\n";
        return 2;
    }

    darkz::cpu::GuestMemory memory;
    darkz::cpu::VitaLoadOptions options{};
    options.load_bias = -0x10000000ll; // 0x81000000 -> 0x71000000
    options.patch_audited_function_imports = false;
    options.resolve_audited_variable_imports = false;
    const auto loaded = darkz::cpu::VitaElfLoader::Load(bytes, memory, options);
    std::cout << "loaded=" << loaded.loaded << "\n"
              << "module=" << loaded.module_name << "\n"
              << "module_info=0x" << std::hex << loaded.module_info_va << "\n"
              << "module_start=0x" << loaded.module_start_va << "\n"
              << std::dec << "segments=" << loaded.segments.size() << "\n"
              << "relocations=" << loaded.relocation_count << "\n"
              << "exported_variables=" << loaded.exported_variables.size() << "\n";
    if (!loaded.error.empty()) std::cout << "error=" << loaded.error << "\n";
    if (!loaded.loaded) return 1;

    constexpr std::uint32_t libc = 0xBE43BB07u;
    constexpr std::uint32_t libstdcxx = 0xF7629240u;
    const std::pair<std::uint32_t, std::uint32_t> wanted[] = {
        {libc, 0x36878958u}, {libc, 0x3CE6109Du}, {libc, 0x5D8C1282u},
        {libc, 0x66B7406Cu}, {libc, 0xD662E07Cu}, {libc, 0xDDF9BB09u},
        {libstdcxx, 0x6BC74629u}, {libstdcxx, 0x7321E731u},
        {libstdcxx, 0xBFEF56B5u}, {libstdcxx, 0xF79AE8E1u}
    };

    std::size_t resolved = 0;
    for (const auto [library, nid] : wanted) {
        bool found = false;
        for (const auto& symbol : loaded.exported_variables) {
            if (symbol.library_nid == library && symbol.variable_nid == nid) {
                std::cout << "resolved " << darkz::cpu::ResolveVitaVariableName(library, nid)
                          << " -> 0x" << std::hex << symbol.guest_address << std::dec
                          << " mapped=" << memory.IsMapped(symbol.guest_address, 1)
                          << " head0=0x" << memory.Read32(symbol.guest_address)
                          << " head1=0x" << memory.Read32(symbol.guest_address + 4)
                          << " head0_mapped=" << memory.IsMapped(memory.Read32(symbol.guest_address) & ~1u, 4)
                          << "\n";
                found = true;
                ++resolved;
                break;
            }
        }
        if (!found) {
            std::cout << "missing library=0x" << std::hex << library
                      << " nid=0x" << nid << std::dec << "\n";
        }
    }
    std::cout << "requested_variables_resolved=" << resolved << "/10\n";
    return resolved == 10 ? 0 : 3;
}
