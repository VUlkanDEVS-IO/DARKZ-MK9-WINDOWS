#include "cpu/cxx_abi_hle.hpp"

#include "cpu/generated_imports.hpp"

#include <algorithm>
#include <utility>

namespace darkz::cpu {
namespace {
constexpr std::uint32_t SceLibc = 0xBE43BB07u;
constexpr std::uint64_t GuardInitialized = 1ull;
constexpr std::uint64_t GuardInProgress = 2ull;
}

bool CxxAbiRuntime::Register(ImportDispatcher& dispatcher) {
    const auto add = [&dispatcher](std::uint32_t library, std::uint32_t nid,
                                  ImportDispatcher::Handler handler) {
        const auto id = FindImportId(library, nid);
        if (id == 0) return true; // This module does not import this optional ABI entry point.\n        return dispatcher.Register(id, std::move(handler));
    };

    bool ok = true;
    // Itanium C++ ABI: int __cxa_guard_acquire(uint64_t*).
    ok = add(SceLibc, 0xD0310E31u, [](auto& r, auto& m) {
        const auto address = r[0];
        const auto guard = m.Read64(address);
        if ((guard & (GuardInitialized | GuardInProgress)) != 0) {
            r[0] = 0;
            return;
        }
        if (!m.Write64(address, guard | GuardInProgress)) {
            r[0] = static_cast<std::uint32_t>(-1);
            return;
        }
        r[0] = 1;
    }) && ok;

    // void __cxa_guard_release(uint64_t*).
    ok = add(SceLibc, 0x4ED1056Fu, [](auto& r, auto& m) {
        const auto address = r[0];
        const auto guard = m.Read64(address);
        if (!m.Write64(address, (guard & ~GuardInProgress) | GuardInitialized))
            r[0] = static_cast<std::uint32_t>(-1);
        else
            r[0] = 0;
    }) && ok;

    // void __cxa_guard_abort(uint64_t*).
    ok = add(SceLibc, 0xD18E461Du, [](auto& r, auto& m) {
        const auto address = r[0];
        const auto guard = m.Read64(address);
        if (!m.Write64(address, guard & ~(GuardInitialized | GuardInProgress)))
            r[0] = static_cast<std::uint32_t>(-1);
        else
            r[0] = 0;
    }) && ok;

    // int __cxa_atexit(void (*fn)(void*), void* object, void* dso).
    ok = add(SceLibc, 0x33B83B70u, [this](auto& r, auto&) {
        if (r[0] == 0) { r[0] = static_cast<std::uint32_t>(-1); return; }
        destructors_.push_back({r[0], r[1], r[2]});
        r[0] = 0;
    }) && ok;

    // int __aeabi_atexit(void* object, void (*fn)(void*), void* dso).
    ok = add(SceLibc, 0xEDC939E1u, [this](auto& r, auto&) {
        if (r[1] == 0) { r[0] = static_cast<std::uint32_t>(-1); return; }
        destructors_.push_back({r[1], r[0], r[2]});
        r[0] = 0;
    }) && ok;

    // Vita libc sets a main DSO token before registering static destructors.
    ok = add(SceLibc, 0xBFE02B3Au, [this](auto& r, auto&) {
        main_dso_handle_ = r[0];
        r[0] = 0;
    }) && ok;

    return ok;
}
} // namespace darkz::cpu
