#include "cpu/libc_hle.hpp"

#include "cpu/generated_imports.hpp"

#include <cctype>
#include <cstdint>
#include <utility>

namespace darkz::cpu {
namespace {

constexpr std::uint32_t SceLibc = 0xBE43BB07u;
constexpr std::uint32_t SceLibKernel = 0xCAE9ACE6u;
constexpr std::uint32_t MaxCopyBytes = 0x10000000u;
constexpr std::uint32_t MaxStringScan = 0x01000000u;


std::uint8_t LowerAscii(std::uint8_t value) {
    if (value >= 'A' && value <= 'Z')
        return static_cast<std::uint8_t>(value + ('a' - 'A'));
    return value;
}

} // namespace

bool RegisterCoreLibcImports(ImportDispatcher& dispatcher) {
    const auto add = [&dispatcher](std::uint32_t library, std::uint32_t nid,
                                   ImportDispatcher::Handler handler) {
        const auto id = FindImportId(library, nid);
        return id != 0 && dispatcher.Register(id, std::move(handler));
    };

    bool ok = true;
    ok = add(SceLibc, 0x7205BFDBu, [](auto& r, auto& m) { // memcpy
        const auto dst = r[0], src = r[1], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(src) + size > (std::uint64_t{1} << 32) ||
            static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        for (std::uint32_t i = 0; i < size; ++i)
            if (!m.Write8(dst + i, m.Read8(src + i))) { r[0] = 0; return; }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibc, 0xAF5C218Du, [](auto& r, auto& m) { // memmove
        const auto dst = r[0], src = r[1], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(src) + size > (std::uint64_t{1} << 32) ||
            static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        if (dst < src || static_cast<std::uint64_t>(dst) >= static_cast<std::uint64_t>(src) + size) {
            for (std::uint32_t i = 0; i < size; ++i)
                if (!m.Write8(dst + i, m.Read8(src + i))) { r[0] = 0; return; }
        } else {
            for (std::uint32_t i = size; i > 0; --i)
                if (!m.Write8(dst + i - 1, m.Read8(src + i - 1))) { r[0] = 0; return; }
        }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibc, 0x6DC1F0D8u, [](auto& r, auto& m) { // memset
        const auto dst = r[0], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        for (std::uint32_t i = 0; i < size; ++i)
            if (!m.Write8(dst + i, static_cast<std::uint8_t>(r[1]))) { r[0] = 0; return; }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibc, 0x8AECC873u, [](auto& r, auto& m) { // strlen
        const auto src = r[0];
        std::uint32_t size = 0;
        while (size < MaxStringScan && m.Read8(src + size) != 0) ++size;
        r[0] = size;
    }) && ok;

    ok = add(SceLibc, 0x1B58FA3Bu, [](auto& r, auto& m) { // strcmp
        const auto a = r[0], b = r[1];
        for (std::uint32_t i = 0; i < MaxStringScan; ++i) {
            const auto x = m.Read8(a + i), y = m.Read8(b + i);
            if (x != y) { r[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(x) - static_cast<std::int32_t>(y)); return; }
            if (x == 0) { r[0] = 0; return; }
        }
        r[0] = 0;
    }) && ok;

    ok = add(SceLibc, 0x184C4B07u, [](auto& r, auto& m) { // strcasecmp
        const auto a = r[0], b = r[1];
        for (std::uint32_t i = 0; i < MaxStringScan; ++i) {
            const auto x = LowerAscii(m.Read8(a + i)), y = LowerAscii(m.Read8(b + i));
            if (x != y) { r[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(x) - static_cast<std::int32_t>(y)); return; }
            if (x == 0) { r[0] = 0; return; }
        }
        r[0] = 0;
    }) && ok;

    ok = add(SceLibc, 0x9F87712Du, [](auto& r, auto& m) { // strncpy
        const auto dst = r[0], src = r[1], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(src) + size > (std::uint64_t{1} << 32) ||
            static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        bool terminated = false;
        for (std::uint32_t i = 0; i < size; ++i) {
            const auto value = terminated ? 0 : m.Read8(src + i);
            if (value == 0) terminated = true;
            if (!m.Write8(dst + i, value)) { r[0] = 0; return; }
        }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibKernel, 0x14E9DBD7u, [](auto& r, auto& m) { // sceClibMemcpy
        const auto dst = r[0], src = r[1], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(src) + size > (std::uint64_t{1} << 32) ||
            static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        for (std::uint32_t i = 0; i < size; ++i)
            if (!m.Write8(dst + i, m.Read8(src + i))) { r[0] = 0; return; }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibKernel, 0x632980D7u, [](auto& r, auto& m) { // sceClibMemset
        const auto dst = r[0], size = r[2];
        if (size > MaxCopyBytes || static_cast<std::uint64_t>(dst) + size > (std::uint64_t{1} << 32)) { r[0] = 0; return; }
        for (std::uint32_t i = 0; i < size; ++i)
            if (!m.Write8(dst + i, static_cast<std::uint8_t>(r[1]))) { r[0] = 0; return; }
        r[0] = dst;
    }) && ok;

    ok = add(SceLibKernel, 0x9CC2BFDFu, [](auto& r, auto& m) { // sceClibMemcmp
        const auto a = r[0], b = r[1], size = r[2];
        if (size > MaxCopyBytes) { r[0] = 0; return; }
        for (std::uint32_t i = 0; i < size; ++i) {
            const auto x = m.Read8(a + i), y = m.Read8(b + i);
            if (x != y) { r[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(x) - static_cast<std::int32_t>(y)); return; }
        }
        r[0] = 0;
    }) && ok;

    ok = add(SceLibKernel, 0xB54C0BE4u, [](auto& r, auto& m) { // sceClibStrncasecmp
        const auto a = r[0], b = r[1], size = r[2];
        for (std::uint32_t i = 0; i < size && i < MaxStringScan; ++i) {
            const auto x = LowerAscii(m.Read8(a + i)), y = LowerAscii(m.Read8(b + i));
            if (x != y) { r[0] = static_cast<std::uint32_t>(static_cast<std::int32_t>(x) - static_cast<std::int32_t>(y)); return; }
            if (x == 0) { r[0] = 0; return; }
        }
        r[0] = 0;
    }) && ok;

    ok = add(SceLibKernel, 0x6E728AAEu, [](auto& r, auto& m) { // sceClibStrrchr
        const auto src = r[0], needle = static_cast<std::uint8_t>(r[1]);
        std::uint32_t last = 0;
        for (std::uint32_t i = 0; i < MaxStringScan; ++i) {
            const auto value = m.Read8(src + i);
            if (value == needle) last = src + i;
            if (value == 0) { r[0] = last; return; }
        }
        r[0] = last;
    }) && ok;

    return ok;
}

} // namespace darkz::cpu
