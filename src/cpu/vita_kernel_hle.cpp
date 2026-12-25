#include "cpu/vita_kernel_hle.hpp"

#include "cpu/generated_imports.hpp"

#include <utility>
#include <algorithm>

namespace darkz::cpu {
namespace {
constexpr std::uint32_t SceLibKernel = 0xCAE9ACE6u;
constexpr std::uint32_t SceThreadmgr = 0x859A24B1u;
}

bool VitaKernelRuntime::Register(ImportDispatcher& dispatcher) {
    const auto add = [&dispatcher](std::uint32_t library, std::uint32_t nid,
                                  ImportDispatcher::Handler handler) {
        const auto id = FindImportId(library, nid);
        return id != 0 && dispatcher.Register(id, std::move(handler));
    };
    bool ok = true;

    // Main guest thread is represented by a stable synthetic handle until
    // the scheduler and CreateThread/StartThread HLE are implemented.
    ok = add(SceLibKernel, 0x0FB972F9u, [](auto& r, auto&) {
        r[0] = 1;
    }) && ok;

    ok = add(SceLibKernel, 0xB110C123u, [this](auto& r, auto&) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - epoch_).count();
        r[0] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(us));
        r[1] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(us) >> 32);
    }) && ok;

    ok = add(SceLibKernel, 0xE9F973B1u, [this](auto& r, auto&) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - epoch_).count();
        r[0] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(us));
    }) && ok;

    // sceKernelDelayThread(uint32_t microseconds): the boot probe is single-threaded,
    // so a bounded host sleep models the current guest thread blocking/yielding.
    ok = add(SceThreadmgr, 0x4B675D05u, [](auto& r, auto&) {
        constexpr std::uint32_t MaxSingleDelayUs = 10000000u;
        const auto delay = std::min(r[0], MaxSingleDelayUs);
        if (delay != 0) std::this_thread::sleep_for(std::chrono::microseconds(delay));
        r[0] = 0;
    }) && ok;

    return ok;
}
} // namespace darkz::cpu
