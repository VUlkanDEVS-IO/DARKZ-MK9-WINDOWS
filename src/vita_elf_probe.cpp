#include "cpu/guest_memory.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_import_registry.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: darkz_vita_elf_probe <path-to-eboot.bin>\n";
        return 2;
    }
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) {
        std::cerr << "could not open ELF input\n";
        return 2;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                    std::istreambuf_iterator<char>());
    darkz::cpu::GuestMemory memory;
    darkz::cpu::VitaLoadOptions options{};
    options.patch_audited_function_imports = true;
    options.resolve_audited_variable_imports = true;
    const auto result = darkz::cpu::VitaElfLoader::Load(bytes, memory, options);
    std::cout << "loaded=" << result.loaded << "\n"
              << "can_start=" << result.can_start << "\n"
              << "image_base=0x" << std::hex << result.image_base << "\n"
              << "module_info=0x" << result.module_info_va << "\n"
              << "module_start=0x" << result.module_start_va << "\n"
              << "process_param=0x" << result.process_param_va << "\n"
              << "sce_libc_param=0x" << result.sce_libc_param_va << "\n"
              << std::dec << "segments=" << result.segments.size() << "\n"
              << "relocations=" << result.relocation_count << "\n"
              << "patched_function_imports=" << result.patched_function_imports << "\n"
              << "unresolved_variable_imports=" << result.unresolved_variables.size() << "\n";
    if (!result.error.empty()) std::cout << "note=" << result.error << "\n";
    for (const auto& [library, nid] : result.unresolved_variables)
        std::cout << "unresolved_variable " << darkz::cpu::ResolveVitaVariableName(library, nid)
                  << " library=0x" << std::hex << library << " nid=0x" << nid << std::dec << "\n";
    return result.loaded ? 0 : 1;
}
