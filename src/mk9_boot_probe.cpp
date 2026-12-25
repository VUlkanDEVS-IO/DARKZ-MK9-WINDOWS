#include "cpu/arm_jit_runtime.hpp"
#include "cpu/cxx_abi_hle.hpp"
#include "cpu/generated_imports.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/libc_hle.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_import_registry.hpp"
#include "cpu/vita_kernel_hle.hpp"

#include <fstream>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <vector>

namespace {
std::vector<std::uint8_t> ReadFile(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
const char* Reason(darkz::cpu::ArmJitRuntime::StopReason reason) {
    using R = darkz::cpu::ArmJitRuntime::StopReason;
    switch (reason) {
    case R::BudgetExhausted: return "budget_exhausted";
    case R::UnhandledImport: return "unhandled_import";
    case R::GuestException: return "guest_exception";
    case R::InterpreterFallback: return "interpreter_fallback";
    case R::JitStopped: return "jit_stopped";
    }
    return "unknown";
}
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: darkz_mk9_boot_probe <path-to-eboot.bin> <path-to-libc.suprx>\n";
        return 2;
    }
    const auto eboot = ReadFile(argv[1]);
    const auto libc = ReadFile(argv[2]);
    if (eboot.empty() || libc.empty()) {
        std::cerr << "could not read original eboot.bin and libc.suprx\n";
        return 2;
    }

    darkz::cpu::GuestMemory memory;
    darkz::cpu::VitaLoadOptions libc_options{};
    libc_options.load_bias = -0x10000000ll;
    libc_options.patch_audited_function_imports = false;
    libc_options.resolve_audited_variable_imports = false;
    const auto libc_loaded = darkz::cpu::VitaElfLoader::Load(libc, memory, libc_options);
    if (!libc_loaded.loaded || libc_loaded.module_name != "SceLibc") {
        std::cerr << "libc.suprx load failed: " << libc_loaded.error << "\n";
        return 3;
    }

    darkz::cpu::VitaLoadOptions game_options{};
    game_options.resolve_variable = [&libc_loaded](std::uint32_t library, std::uint32_t nid)
        -> std::optional<std::uint32_t> {
        for (const auto& symbol : libc_loaded.exported_variables)
            if (symbol.library_nid == library && symbol.variable_nid == nid)
                return symbol.guest_address;
        return std::nullopt;
    };
    const auto game = darkz::cpu::VitaElfLoader::Load(eboot, memory, game_options);
    std::cout << "libc_loaded=" << libc_loaded.loaded
              << " libc_relocations=" << libc_loaded.relocation_count
              << " libc_exports=" << libc_loaded.exported_variables.size() << "\n"
              << "game_loaded=" << game.loaded
              << " game_can_start=" << game.can_start
              << " game_module=" << game.module_name << "\n"
              << "module_start=0x" << std::hex << game.module_start_va << std::dec << "\n"
              << "resolved_variable_slots=" << (10 - game.unresolved_variables.size())
              << "/10 patched_function_imports=" << game.patched_function_imports << "\n";
    for (const auto [library, nid] : game.unresolved_variables)
        std::cout << "unresolved variable library=0x" << std::hex << library
                  << " nid=0x" << nid << std::dec << "\n";
    if (!game.loaded || !game.can_start || game.module_start_va == 0) {
        std::cerr << "module_start was not entered: loader preconditions failed\n";
        return 4;
    }

    darkz::cpu::ImportDispatcher imports;
    if (!darkz::cpu::RegisterCoreLibcImports(imports)) {
        std::cerr << "libc HLE registration failed\n";
        return 5;
    }
    darkz::cpu::CxxAbiRuntime cxx;
    darkz::cpu::VitaKernelRuntime kernel(memory, std::filesystem::path(argv[1]).parent_path());
    if (!cxx.Register(imports) || !kernel.Register(imports)) {
        std::cerr << "C++ ABI/kernel HLE registration failed\n";
        return 5;
    }

    constexpr std::uint32_t stack_base = 0x6F000000u;
    constexpr std::uint32_t stack_size = 0x10000u;
    constexpr std::uint32_t return_sentinel = stack_base + 0x100u;
    if (!memory.MapRegion(stack_base, stack_size) ||
        !memory.Write16(return_sentinel, 0xDE00u)) {
        std::cerr << "could not map the isolated module_start stack/sentinel\n";
        return 6;
    }

    darkz::cpu::ArmJitRuntime runtime(memory, imports);
    const auto entry_pc = game.module_start_va & ~1u;
    const bool thumb_entry = (memory.Read16(entry_pc) & 0xF800u) == 0xF000u;
    const std::uint32_t entry_cpsr = thumb_entry ? (1u << 5) : 0u;
    runtime.SetEntry(entry_pc, stack_base + stack_size - 16,
                     return_sentinel | (thumb_entry ? 1u : 0u), entry_cpsr);
    runtime.Registers()[0] = 0; // size = 0
    runtime.Registers()[1] = 0; // argp = nullptr
    std::cout << "module_start_isa=" << (thumb_entry ? "Thumb" : "ARM") << "\n";
    const auto run = runtime.RunForTicks(100000000);
    const auto& regs = runtime.Registers();

    std::cout << "module_start_stop=" << Reason(run.reason)
              << " detail=0x" << std::hex << run.detail
              << " pc=0x" << regs[15] << " r0=0x" << regs[0]
              << " sp=0x" << regs[13] << " lr=0x" << regs[14] << std::dec << "\n"
              << "startup_wait_global[0x81D8D650]=0x" << std::hex
              << memory.Read32(0x81D8D650u) << std::dec << "\n";
    if (run.reason == darkz::cpu::ArmJitRuntime::StopReason::UnhandledImport) {
        if (const auto* symbol = darkz::cpu::FindImportById(run.detail))
            std::cout << "first_unhandled_import=" << symbol->library << "::"
                      << symbol->name << " library_nid=0x" << std::hex
                      << symbol->library_nid << " function_nid=0x"
                      << symbol->function_nid << std::dec << "\n";
        else
            std::cout << "first_unhandled_import_id=" << run.detail << "\n";
        return 10;
    }
    if (run.reason == darkz::cpu::ArmJitRuntime::StopReason::GuestException &&
        run.detail == return_sentinel) {
        std::cout << "module_start_returned=1 result=0x" << std::hex << regs[0] << std::dec << "\n";
        return 0;
    }
    std::cout << "module_start_returned=0 (controlled stop; no claim of successful game boot)\n";
    return 11;
}
