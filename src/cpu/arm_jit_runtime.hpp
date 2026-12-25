#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/exclusive_monitor.h>

#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"

namespace darkz::cpu {

class ArmJitRuntime final {
public:
    enum class StopReason {
        BudgetExhausted,
        UnhandledImport,
        GuestException,
        InterpreterFallback,
        JitStopped,
        ThreadExit,
    };

    struct RunResult {
        StopReason reason{StopReason::JitStopped};
        std::uint32_t detail{};
    };

    ArmJitRuntime(GuestMemory& memory, ImportDispatcher& imports);

    void SetEntry(std::uint32_t pc, std::uint32_t sp, std::uint32_t lr,
                  std::uint32_t cpsr = 0);

    RunResult RunForTicks(std::uint64_t tick_budget);
    bool RunSubroutine(std::uint32_t entry, std::uint32_t stack_pointer,
                       std::uint32_t argument_size, std::uint32_t argument_pointer,
                       std::uint64_t tick_budget, std::uint32_t& return_value);
    void RequestThreadExit() noexcept { pending_thread_exit_ = true; }

    const std::array<std::uint32_t, 16>& Registers() const { return jit_.Regs(); }
    std::array<std::uint32_t, 16>& Registers() { return jit_.Regs(); }
    std::uint32_t Cpsr() const { return jit_.Cpsr(); }

private:
    class Callbacks final : public Dynarmic::A32::UserCallbacks {
    public:
        explicit Callbacks(ArmJitRuntime& owner) : owner_(owner) {}

        std::uint8_t MemoryRead8(std::uint32_t address) override;
        std::uint16_t MemoryRead16(std::uint32_t address) override;
        std::uint32_t MemoryRead32(std::uint32_t address) override;
        std::uint64_t MemoryRead64(std::uint32_t address) override;

        void MemoryWrite8(std::uint32_t address, std::uint8_t value) override;
        void MemoryWrite16(std::uint32_t address, std::uint16_t value) override;
        void MemoryWrite32(std::uint32_t address, std::uint32_t value) override;
        void MemoryWrite64(std::uint32_t address, std::uint64_t value) override;

        bool MemoryWriteExclusive8(std::uint32_t address, std::uint8_t value, std::uint8_t expected) override;
        bool MemoryWriteExclusive16(std::uint32_t address, std::uint16_t value, std::uint16_t expected) override;
        bool MemoryWriteExclusive32(std::uint32_t address, std::uint32_t value, std::uint32_t expected) override;
        bool MemoryWriteExclusive64(std::uint32_t address, std::uint64_t value, std::uint64_t expected) override;

        void InterpreterFallback(std::uint32_t pc, std::size_t num_instructions) override;
        void CallSVC(std::uint32_t swi) override;
        void ExceptionRaised(std::uint32_t pc, Dynarmic::A32::Exception exception) override;
        void AddTicks(std::uint64_t ticks) override;
        std::uint64_t GetTicksRemaining() override;

        void SetTickBudget(std::uint64_t ticks) { ticks_remaining_ = ticks; }

    private:
        ArmJitRuntime& owner_;
        std::uint64_t ticks_remaining_{};
    };

    static Dynarmic::A32::UserConfig MakeConfig(Callbacks& callbacks, GuestMemory& memory,
                                                 Dynarmic::ExclusiveMonitor& monitor);

    GuestMemory& memory_;
    ImportDispatcher& imports_;
    Dynarmic::ExclusiveMonitor exclusive_monitor_{1};
    Callbacks callbacks_;
    Dynarmic::A32::Jit jit_;
    std::optional<std::uint32_t> pending_svc_;
    std::optional<std::uint32_t> pending_exception_pc_;
    std::optional<std::uint32_t> pending_interpreter_pc_;
    bool pending_thread_exit_{};
};

} // namespace darkz::cpu
