#include "cpu/arm_jit_runtime.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/vita_module_registry.hpp"

#include <array>
#include <cstdint>
#include <iostream>

namespace {
bool Check(bool value, const char* message) {
    if (!value) std::cerr << message << '\n';
    return value;
}
}

int main() {
    using namespace darkz::cpu;
    GuestMemory memory;
    std::array<std::uint8_t, 0x3000> bytes{};
    if (!memory.MapRegion(0x1000, bytes.size(), bytes)) return 1;

    constexpr std::uint32_t Library = 0x11223344u;
    constexpr std::uint32_t Function = 0x55667788u;
    constexpr std::uint32_t Variable = 0xAABBCCDDu;
    constexpr std::uint32_t Stub = 0x1000u;
    constexpr std::uint32_t VariableSlot = 0x1200u;
    constexpr std::uint32_t ProviderVariable = 0x2500u;
    constexpr std::uint32_t ThumbFunction = 0x2001u;

    // Thumb body: movs r0,#42; bx lr. Return to a deliberate unhandled SVC.
    if (!memory.Write16(0x2000u, 0x202Au) ||
        !memory.Write16(0x2002u, 0x4770u) ||
        !memory.Write32(0x1100u, 0xEF000777u) ||
        !memory.Write32(VariableSlot, 0)) return 2;

    VitaLoadResult provider{};
    provider.loaded = true;
    provider.module_name = "provider";
    provider.exported_functions.push_back({Library, Function, ThumbFunction});
    provider.exported_variables.push_back({Library, Variable, ProviderVariable});

    VitaLoadResult consumer{};
    consumer.loaded = true;
    consumer.module_name = "consumer";
    consumer.module_start_va = 0x1000u;
    consumer.imported_functions.push_back({Library, Function, Stub, 0});
    consumer.imported_variables.push_back({Library, Variable, VariableSlot, 0});

    VitaModuleRegistry modules;
    if (!Check(modules.RegisterModule(provider), "provider registration failed")) return 3;
    ImportDispatcher dispatcher;
    const auto stats = modules.ResolveImports(consumer, memory, dispatcher);
    if (!Check(stats.functions_resolved == 1 && stats.variables_resolved == 1,
               "NID imports were not fully resolved") ||
        !Check(consumer.can_start, "consumer should be startable after linking") ||
        !Check(memory.Read32(VariableSlot) == ProviderVariable,
               "imported variable slot does not point to provider")) return 4;

    ArmJitRuntime runtime(memory, dispatcher);
    runtime.SetEntry(Stub, 0x2F00u, 0x1100u, 0);
    const auto run = runtime.RunForTicks(1000);
    if (!Check(run.reason == ArmJitRuntime::StopReason::UnhandledImport &&
               run.detail == 0x777u, "guest import trampoline did not return to caller") ||
        !Check(runtime.Registers()[0] == 42u, "ARM-to-Thumb guest function returned wrong value") ||
        !Check((runtime.Cpsr() & (1u << 5)) == 0,
               "BX LR did not restore the caller ARM state")) return 5;

    std::cout << "Vita NID registry, variable linking and ARM/Thumb guest trampoline passed\n";
    return 0;
}
