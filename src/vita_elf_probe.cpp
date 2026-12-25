#include "cpu/guest_memory.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_import_registry.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: darkz_vita_elf_probe <path-to-eboot.bin>
";
        return 2;
    }
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) {
        std::cerr << "could not open ELF input
";
        return 2;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                    std::istreambuf_iterator<char>());
    darkz::cpu::GuestMemory memory;
    darkz::cpu::VitaLoadOptions options{};
    options.patch_audited_function_imports = true;
    options.resolve_audited_variable_imports = true;
    const auto result = darkz::cpu::VitaElfLoader::Load(bytes, memory, options);
    std::cout << "loaded=" << result.loaded << "
"
              << "can_start=" << result.can_start << "
"
              << "image_base=0x" << std::hex << result.image_base << "
"
              << "module_info=0x" << result.module_info_va << "
"
              << "module_start=0x" << result.module_start_va << "
"
              << std::dec << "segments=" << result.segments.size() << "
"
              << "relocations=" << result.relocation_count << "
"
              << "patched_function_imports=" << result.patched_function_imports << "
"
              << "unresolved_variable_imports=" << result.unresolved_variables.size() << "
";
    if (!result.error.empty()) std::cout << "note=" << result.error << "
";
    for (const auto& [library, nid] : result.unresolved_variables)
        std::cout << "unresolved_variable library=0x" << std::hex << library
                  << " nid=0x" << nid << std::dec << "
";
    return result.loaded ? 0 : 1;
}
