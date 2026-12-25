#include "cpu/arm_jit_runtime.hpp"

#include <algorithm>
#include <limits>

namespace darkz::cpu {

Dynarmic::A32::UserConfig ArmJitRuntime::MakeConfig(Callbacks& callbacks, GuestMemory& memory) {
    Dynarmic::A32::UserConfig config{};
    config.callbacks = &callbacks;
    config.arch_version = Dynarmic::A32::ArchVersion::v7;
    config.page_table = memory.GetPageTable();
    config.absolute_offset_page_table = false;
    return config;
}

ArmJitRuntime::ArmJitRuntime(GuestMemory& memory, ImportDispatcher& imports)
    : memory_(memory),
      imports_(imports),
      callbacks_(*this),
      jit_(MakeConfig(callbacks_, memory_)) {}

void ArmJitRuntime::SetEntry(std::uint32_t pc, std::uint32_t sp, std::uint32_t lr, std::uint32_t cpsr) {
    auto& regs = jit_.Regs();
    regs[13] = sp;
    regs[14] = lr;
    regs[15] = pc;
    jit_.SetCpsr(cpsr);
    pending_svc_.reset();
    pending_exception_pc_.reset();
    pending_interpreter_pc_.reset();
}

ArmJitRuntime::RunResult ArmJitRuntime::RunForTicks(std::uint64_t tick_budget) {
    callbacks_.SetTickBudget(tick_budget);
    for (;;) {
        const auto reason = jit_.Run();

        if (pending_svc_) {
            const auto import_id = *pending_svc_;
            pending_svc_.reset();
            if (!imports_.Dispatch(import_id, jit_.Regs(), memory_))
                return {StopReason::UnhandledImport, import_id};
            jit_.ClearHalt(Dynarmic::HaltReason::UserDefined1);
            if (callbacks_.GetTicksRemaining() == 0)
                return {StopReason::BudgetExhausted, 0};
            continue;
        }

        if (pending_exception_pc_)
            return {StopReason::GuestException, *pending_exception_pc_};
        if (pending_interpreter_pc_)
            return {StopReason::InterpreterFallback, *pending_interpreter_pc_};
        if (callbacks_.GetTicksRemaining() == 0 || Dynarmic::Has(reason, Dynarmic::HaltReason::Step))
            return {StopReason::BudgetExhausted, 0};
        return {StopReason::JitStopped, static_cast<std::uint32_t>(reason)};
    }
}

std::uint8_t ArmJitRuntime::Callbacks::MemoryRead8(std::uint32_t a) { return owner_.memory_.Read8(a); }
std::uint16_t ArmJitRuntime::Callbacks::MemoryRead16(std::uint32_t a) { return owner_.memory_.Read16(a); }
std::uint32_t ArmJitRuntime::Callbacks::MemoryRead32(std::uint32_t a) { return owner_.memory_.Read32(a); }
std::uint64_t ArmJitRuntime::Callbacks::MemoryRead64(std::uint32_t a) { return owner_.memory_.Read64(a); }

void ArmJitRuntime::Callbacks::MemoryWrite8(std::uint32_t a, std::uint8_t v) { owner_.memory_.Write8(a, v); }
void ArmJitRuntime::Callbacks::MemoryWrite16(std::uint32_t a, std::uint16_t v) { owner_.memory_.Write16(a, v); }
void ArmJitRuntime::Callbacks::MemoryWrite32(std::uint32_t a, std::uint32_t v) { owner_.memory_.Write32(a, v); }
void ArmJitRuntime::Callbacks::MemoryWrite64(std::uint32_t a, std::uint64_t v) { owner_.memory_.Write64(a, v); }

bool ArmJitRuntime::Callbacks::MemoryWriteExclusive8(std::uint32_t a, std::uint8_t v, std::uint8_t e) {
    return owner_.memory_.WriteExclusive8(a, v, e);
}
bool ArmJitRuntime::Callbacks::MemoryWriteExclusive16(std::uint32_t a, std::uint16_t v, std::uint16_t e) {
    return owner_.memory_.WriteExclusive16(a, v, e);
}
bool ArmJitRuntime::Callbacks::MemoryWriteExclusive32(std::uint32_t a, std::uint32_t v, std::uint32_t e) {
    return owner_.memory_.WriteExclusive32(a, v, e);
}
bool ArmJitRuntime::Callbacks::MemoryWriteExclusive64(std::uint32_t a, std::uint64_t v, std::uint64_t e) {
    return owner_.memory_.WriteExclusive64(a, v, e);
}

void ArmJitRuntime::Callbacks::InterpreterFallback(std::uint32_t pc, std::size_t) {
    owner_.pending_interpreter_pc_ = pc;
    owner_.jit_.HaltExecution(Dynarmic::HaltReason::UserDefined2);
}

void ArmJitRuntime::Callbacks::CallSVC(std::uint32_t swi) {
    owner_.pending_svc_ = swi;
    owner_.jit_.HaltExecution(Dynarmic::HaltReason::UserDefined1);
}

void ArmJitRuntime::Callbacks::ExceptionRaised(std::uint32_t pc, Dynarmic::A32::Exception) {
    owner_.pending_exception_pc_ = pc;
    owner_.jit_.HaltExecution(Dynarmic::HaltReason::UserDefined3);
}

void ArmJitRuntime::Callbacks::AddTicks(std::uint64_t ticks) {
    ticks_remaining_ = ticks >= ticks_remaining_ ? 0 : ticks_remaining_ - ticks;
}

std::uint64_t ArmJitRuntime::Callbacks::GetTicksRemaining() {
    return ticks_remaining_;
}

} // namespace darkz::cpu
