#include "cpu/arm_jit_runtime.hpp"
#include "cpu/cxx_abi_hle.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/libc_hle.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_import_registry.hpp"
#include "cpu/vita_kernel_hle.hpp"
#include "cpu/vita_module_registry.hpp"
#include "graphics/vita_gxm_hle.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {
std::vector<std::uint8_t> ReadFile(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

darkz::cpu::VitaLoadResult LoadModule(const std::vector<std::uint8_t>& bytes,
                                     darkz::cpu::GuestMemory& memory,
                                     std::int64_t bias) {
    darkz::cpu::VitaLoadOptions options{};
    options.load_bias = bias;
    options.patch_audited_function_imports = false;
    options.resolve_audited_variable_imports = false;
    return darkz::cpu::VitaElfLoader::Load(bytes, memory, options);
}

const char* Reason(darkz::cpu::ArmJitRuntime::StopReason reason) {
    using R = darkz::cpu::ArmJitRuntime::StopReason;
    switch (reason) {
    case R::BudgetExhausted: return "budget_exhausted";
    case R::UnhandledImport: return "unhandled_import";
    case R::GuestException: return "guest_exception";
    case R::InterpreterFallback: return "interpreter_fallback";
    case R::JitStopped: return "jit_stopped";
    case R::ThreadExit: return "thread_exit";
    }
    return "unknown";
}

bool IsThumb(darkz::cpu::GuestMemory& memory, std::uint32_t entry) {
    if ((entry & 1u) != 0) return true;
    const auto first = memory.Read16(entry);
    return (first & 0xF800u) == 0xF000u || (first & 0xF800u) == 0xE800u;
}

darkz::cpu::ArmJitRuntime::RunResult RunModuleStart(
    darkz::cpu::ArmJitRuntime& runtime, darkz::cpu::GuestMemory& memory,
    const darkz::cpu::VitaLoadResult& module, std::uint32_t stack_base,
    const char* label, std::uint64_t ticks, darkz::cpu::ImportDispatcher& imports) {
    using namespace darkz::cpu;
    if (module.module_start_va == 0) {
        std::cout << label << "_module_start=absent\n";
        return {ArmJitRuntime::StopReason::JitStopped, 0};
    }
    constexpr std::uint32_t StackSize = 0x10000u;
    constexpr std::uint32_t SentinelOffset = 0x100u;
    const auto sentinel = stack_base + SentinelOffset;
    if (!memory.MapRegion(stack_base, StackSize)) {
        std::cout << label << "_stack_map=failed\n";
        return {ArmJitRuntime::StopReason::JitStopped, 0};
    }
    const bool thumb = IsThumb(memory, module.module_start_va);
    if (thumb) memory.Write16(sentinel, 0xDE00u);
    else memory.Write32(sentinel, 0xE7F000F0u);

    runtime.SetEntry(module.module_start_va & ~1u,
                     stack_base + StackSize - 16u,
                     sentinel | (thumb ? 1u : 0u),
                     thumb ? (1u << 5) : 0u);
    runtime.Registers()[0] = 0;
    runtime.Registers()[1] = 0;
    std::cout << label << "_module_start=0x" << std::hex << module.module_start_va
              << " isa=" << (thumb ? "Thumb" : "ARM") << std::dec << "\n";
    const auto result = runtime.RunForTicks(ticks);
    const auto& regs = runtime.Registers();
    std::cout << label << "_stop=" << Reason(result.reason)
              << " detail=0x" << std::hex << result.detail
              << " pc=0x" << regs[15] << " r0=0x" << regs[0]
              << " sp=0x" << regs[13] << " lr=0x" << regs[14] << std::dec << "\n";
    std::cout << label << "_registers";
    for (std::uint32_t i = 0; i < 16; ++i)
        std::cout << " r" << i << "=0x" << std::hex << regs[i];
    std::cout << std::dec << "\\n";
    if (memory.IsMapped(0x81D92F14u, 4u))
        std::cout << label << "_global_81D92F14=0x" << std::hex
                  << memory.Read32(0x81D92F14u) << std::dec << "\\n";
    if (result.reason == ArmJitRuntime::StopReason::UnhandledImport) {
        if (const auto nid = imports.FindNidForId(result.detail))
            std::cout << label << "_first_unhandled library=0x" << std::hex << nid->first
                      << " function_nid=0x" << nid->second << std::dec << "\n";
    }
    if (result.reason == ArmJitRuntime::StopReason::GuestException &&
        result.detail == sentinel)
        std::cout << label << "_module_start_returned=1\n";
    return result;
}

void PrintStats(const char* name, const darkz::cpu::VitaResolveStats& s) {
    std::cout << name << "_imports functions=" << s.functions_resolved
              << " variables=" << s.variables_resolved
              << " unresolved_functions=" << s.unresolved_functions
              << " unresolved_variables=" << s.unresolved_variables << "\n";
}
}

int main(int argc, char** argv) {
    if (argc != 5 && argc != 6) {
        std::cerr << "usage: darkz_vita_runtime_probe <eboot.bin> <libc.suprx> "
                     "<libfios2.suprx> <libult.suprx> [shaders/index.json]\n";
        return 2;
    }
    const auto eboot_bytes = ReadFile(argv[1]);
    const auto libc_bytes = ReadFile(argv[2]);
    const auto fios_bytes = ReadFile(argv[3]);
    const auto ult_bytes = ReadFile(argv[4]);
    if (eboot_bytes.empty() || libc_bytes.empty() || fios_bytes.empty() || ult_bytes.empty()) {
        std::cerr << "could not read one or more original Vita ELF modules\n";
        return 2;
    }

    using namespace darkz::cpu;
    GuestMemory memory;
    auto game = LoadModule(eboot_bytes, memory, 0);
    auto fios = LoadModule(fios_bytes, memory, -0x0F000000ll);
    auto ult = LoadModule(ult_bytes, memory, -0x0E000000ll);
    auto libc = LoadModule(libc_bytes, memory, -0x10000000ll);
    if (!game.loaded || !fios.loaded || !ult.loaded || !libc.loaded) {
        std::cerr << "ELF load failure game=" << game.error << " fios=" << fios.error
                  << " ult=" << ult.error << " libc=" << libc.error << "\n";
        return 3;
    }

    std::cout << "game=" << game.module_name << " process_param=0x" << std::hex
              << game.process_param_va << " sce_libc_param=0x" << game.sce_libc_param_va
              << "\nfios=" << fios.module_name << " libc=" << libc.module_name
              << " ult=" << ult.module_name << std::dec << "\n";

    VitaModuleRegistry modules;
    if (!modules.RegisterModule(game) || !modules.RegisterModule(fios) ||
        !modules.RegisterModule(ult) || !modules.RegisterModule(libc)) {
        std::cerr << "module export registry rejected duplicate module/export identities\n";
        return 4;
    }

    ImportDispatcher imports;
    if (!RegisterCoreLibcImports(imports)) {
        std::cerr << "core libc HLE registration failed\n";
        return 5;
    }
    CxxAbiRuntime cxx;
    VitaKernelRuntime kernel(memory, std::filesystem::path(argv[1]).parent_path());
    kernel.SetProcessParamAddress(game.process_param_va);
    const auto make_kernel_module = [](const VitaLoadResult& loaded,
                                       std::uint32_t id, std::string path) {
        VitaKernelModuleInfo info{};
        info.module_id = id;
        info.module_name = loaded.module_name;
        info.guest_path = std::move(path);
        info.start_entry = loaded.module_start_va;
        info.state = 2;
        for (const auto& segment : loaded.segments) {
            info.segments.push_back(VitaKernelModuleSegment{
                segment.guest_base, segment.memory_size, segment.file_size, segment.flags});
        }
        return info;
    };
    kernel.SetModules({
        make_kernel_module(game, 1u, "app0:/eboot.bin"),
        make_kernel_module(fios, 2u, "app0:/sce_module/libfios2.suprx"),
        make_kernel_module(ult, 3u, "app0:/sce_module/libult.suprx"),
        make_kernel_module(libc, 4u, "app0:/sce_module/libc.suprx")
    });
    darkz::graphics::VitaGxmRuntime gxm(memory);
    const auto shader_index = argc == 6
        ? std::filesystem::path(argv[5])
        : std::filesystem::path(argv[1]).parent_path() / "shaders" / "index.json";
    if (std::filesystem::exists(shader_index)) {
        std::string shader_error;
        if (!gxm.LoadShaderDatabase(shader_index, shader_error)) {
            std::cerr << "shader database load failed: " << shader_error << "\\n";
            return 5;
        }
        std::cout << "shader_db programs=" << gxm.ShaderDatabase().ProgramCount()
                  << " original_hash_aliases="
                  << gxm.ShaderDatabase().OriginalHashCount() << "\\n";
    } else {
        std::cout << "shader_db=not_found path=" << shader_index.string() << "\\n";
    }
    if (!cxx.Register(imports) || !kernel.Register(imports) || !gxm.Register(imports)) {
        std::cerr << "C++ ABI or kernel HLE registration failed\n";
        return 5;
    }

    const auto fios_stats = modules.ResolveImports(fios, memory, imports);
    const auto ult_stats = modules.ResolveImports(ult, memory, imports);
    const auto libc_stats = modules.ResolveImports(
        libc, memory, imports, [&game](std::uint32_t library, std::uint32_t nid)
            -> std::optional<std::uint32_t> {
            if (library == 0x5AD9C136u && nid == 0xDF084DFAu &&
                game.sce_libc_param_va != 0)
                return game.sce_libc_param_va;
            return std::nullopt;
        });
    const auto game_stats = modules.ResolveImports(game, memory, imports);
    PrintStats("fios2", fios_stats);
    PrintStats("libult", ult_stats);
    PrintStats("libc", libc_stats);
    for (const auto& [library, nid] : libc.unresolved_functions)
        std::cout << "libc_unresolved library=0x" << std::hex << library
                  << " nid=0x" << nid << std::dec << "\\n";
    PrintStats("game", game_stats);
    for (const auto& [library_nid, function_nid] : game.unresolved_functions) {
        const auto* symbol = ResolveVitaImport(library_nid, function_nid);
        std::cout << "game_unresolved library=0x" << std::hex << library_nid
                  << " nid=0x" << function_nid << std::dec;
        if (symbol) std::cout << " name=" << symbol->library << "::" << symbol->name;
        else std::cout << " name=<unknown>";
        std::cout << "\\n";
    }
    std::cout << "libc_can_start=" << libc.can_start
              << " game_can_start=" << game.can_start
              << " game_variable_slots=" << game_stats.variables_resolved << "\n";

    ArmJitRuntime runtime(memory, imports);
    kernel.SetThreadExecutor([&runtime](std::uint32_t entry, std::uint32_t sp,
                                        std::uint32_t arg_size, std::uint32_t arg_ptr,
                                        std::uint32_t& return_value) {
        return runtime.RunSubroutine(entry, sp, arg_size, arg_ptr, 5000000, return_value);
    });
    kernel.SetThreadExitRequester([&runtime] { runtime.RequestThreadExit(); });

    RunModuleStart(runtime, memory, libc, 0x6F000000u, "libc", 50000000, imports);
    RunModuleStart(runtime, memory, game, 0x6F020000u, "mk9", 100000000, imports);
    for (std::uint32_t offset = 0; offset < 0x20u; offset += 4u)
        std::cout << "mk9_sync_word_" << std::hex << (0x81D92F14u + offset)
                  << "=0x" << memory.Read32(0x81D92F14u + offset) << std::dec << "\\n";
    std::cout << "startup_wait_global[0x81D8D650]=0x" << std::hex
              << memory.Read32(0x81D8D650u) << std::dec << "\n";
    return 0;
}
