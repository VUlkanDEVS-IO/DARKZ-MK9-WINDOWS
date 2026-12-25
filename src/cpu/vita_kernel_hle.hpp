#pragma once

#include <chrono>
#include <cstdint>
#include <thread>

#include "cpu/import_dispatcher.hpp"

namespace darkz::cpu {

// Narrow, deterministic host services. Synchronization objects and guest
// thread scheduling are deliberately not emulated by these handlers.
class VitaKernelRuntime final {
public:
    bool Register(ImportDispatcher& dispatcher);
private:
    const std::chrono::steady_clock::time_point epoch_{std::chrono::steady_clock::now()};
};
} // namespace darkz::cpu
