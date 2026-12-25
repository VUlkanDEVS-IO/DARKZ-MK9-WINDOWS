#include "cpu/arm_jit_runtime.hpp"
#include "cpu/import_dispatcher.hpp"

#include <array>
#include <cstdint>
#include <iostream>

int main() {
    using namespace darkz::cpu;

    GuestMemory memory;
    std::array<std::uint8_t, 0x1000> code{};

    if (!memory.MapRegion(0x1000, code.size(), code)) {
        std::cerr << "Could not map ARM test memory\n";
        return 1;
    }

    // Import stub at 0x1000; its return address is the unhandled SVC at 0x1100.
    if (!PatchArmImportStub(memory, 0x1000, 0x123) ||
        !memory.Write32(0x1100, 0xEF000777u)) {
        std::cerr << "Could not write ARM import test code\n";
        return 2;
    }

    ImportDispatcher imports;
    if (!imports.Register(0x123, [](ImportDispatcher::Registers& regs, GuestMemory&) {
            regs[0] = 0x00C0FFEEu;
        })) {
        std::cerr << "Could not register test import\n";
        return 3;
    }

    ArmJitRuntime runtime(memory, imports);
    runtime.SetEntry(0x1000, 0x1800, 0x1100, 0); // ARM state, LR returns to second SVC.
    const auto result = runtime.RunForTicks(100);

    if (result.reason != ArmJitRuntime::StopReason::UnhandledImport || result.detail != 0x777) {
        std::cerr << "Unexpected JIT stop reason/detail: "
                  << static_cast<unsigned>(result.reason) << " / 0x"
                  << std::hex << result.detail << "\n";
        return 4;
    }
    if (runtime.Registers()[0] != 0x00C0FFEEu) {
        std::cerr << "SVC import handler did not update guest R0\n";
        return 5;
    }
    if (memory.Read32(0x1000) != 0xEF000123u || memory.Read32(0x1004) != 0xE12FFF1Eu) {
        std::cerr << "ARM import stub patch encoding is incorrect\n";
        return 6;
    }

    std::cout << "ARMv7 JIT SVC import dispatch contract passed\n";
    return 0;
}
