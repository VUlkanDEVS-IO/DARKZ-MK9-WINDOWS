#include "cpu/generated_imports.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/libc_hle.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

bool Check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool Dispatch(darkz::cpu::ImportDispatcher& dispatcher, std::uint32_t library,
              std::uint32_t nid, darkz::cpu::ImportDispatcher::Registers& regs,
              darkz::cpu::GuestMemory& memory) {
    const auto id = darkz::cpu::FindImportId(library, nid);
    return id != 0 && dispatcher.Dispatch(id, regs, memory);
}

} // namespace

int main() {
    using namespace darkz::cpu;
    GuestMemory memory;
    std::array<std::uint8_t, 0x4000> initial{};
    if (!memory.MapRegion(0x1000, initial.size(), initial)) {
        std::cerr << "Could not map HLE test memory\n";
        return 1;
    }

    ImportDispatcher dispatcher;
    if (!RegisterCoreLibcImports(dispatcher)) {
        std::cerr << "Could not register core libc imports\n";
        return 2;
    }

    constexpr std::uint32_t source = 0x1100;
    constexpr std::uint32_t destination = 0x1200;
    constexpr std::uint32_t other = 0x1300;
    const char hello[] = "hello";
    for (std::uint32_t i = 0; i < sizeof(hello); ++i) {
        if (!memory.Write8(source + i, static_cast<std::uint8_t>(hello[i])) ||
            !memory.Write8(other + i, static_cast<std::uint8_t>(hello[i]))) return 3;
    }

    ImportDispatcher::Registers regs{};
    regs[0] = destination; regs[1] = source; regs[2] = sizeof(hello);
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0x7205BFDBu, regs, memory), "memcpy dispatch failed") ||
        !Check(regs[0] == destination, "memcpy return pointer mismatch")) return 4;
    for (std::uint32_t i = 0; i < sizeof(hello); ++i)
        if (!Check(memory.Read8(destination + i) == static_cast<std::uint8_t>(hello[i]), "memcpy bytes mismatch")) return 5;

    regs = {}; regs[0] = destination;
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0x8AECC873u, regs, memory), "strlen dispatch failed") ||
        !Check(regs[0] == 5, "strlen result mismatch")) return 6;

    regs = {}; regs[0] = destination; regs[1] = other;
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0x1B58FA3Bu, regs, memory), "strcmp dispatch failed") ||
        !Check(static_cast<std::int32_t>(regs[0]) == 0, "strcmp result mismatch")) return 7;

    const char upper[] = "HELLO";
    for (std::uint32_t i = 0; i < sizeof(upper); ++i)
        if (!memory.Write8(0x1400 + i, static_cast<std::uint8_t>(upper[i]))) return 8;
    regs = {}; regs[0] = 0x1400; regs[1] = destination;
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0x184C4B07u, regs, memory), "strcasecmp dispatch failed") ||
        !Check(static_cast<std::int32_t>(regs[0]) == 0, "strcasecmp result mismatch")) return 9;

    regs = {}; regs[0] = 0x1500; regs[1] = 0xA5; regs[2] = 8;
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0x6DC1F0D8u, regs, memory), "memset dispatch failed") ||
        !Check(regs[0] == 0x1500 && memory.Read8(0x1507) == 0xA5, "memset result mismatch")) return 10;

    regs = {}; regs[0] = 0x1201; regs[1] = 0x1200; regs[2] = 5;
    if (!Check(Dispatch(dispatcher, 0xBE43BB07u, 0xAF5C218Du, regs, memory), "memmove dispatch failed") ||
        !Check(memory.Read8(0x1201) == 'h' && memory.Read8(0x1205) == 'o', "memmove overlap mismatch")) return 11;

    regs = {}; regs[0] = source; regs[1] = other; regs[2] = 5;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x9CC2BFDFu, regs, memory), "memcmp dispatch failed") ||
        !Check(static_cast<std::int32_t>(regs[0]) == 0, "memcmp result mismatch")) return 12;

    regs = {}; regs[0] = source; regs[1] = 0x1400; regs[2] = 5;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xB54C0BE4u, regs, memory), "strncasecmp dispatch failed") ||
        !Check(static_cast<std::int32_t>(regs[0]) == 0, "strncasecmp result mismatch")) return 13;

    regs = {}; regs[0] = 0x1400; regs[1] = 'L';
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x6E728AAEu, regs, memory), "strrchr dispatch failed") ||
        !Check(regs[0] == 0x1403, "strrchr result mismatch")) return 14;

    regs = {}; regs[0] = 0x1600; regs[1] = source; regs[2] = sizeof(hello);
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x14E9DBD7u, regs, memory), "sceClibMemcpy dispatch failed") ||
        !Check(memory.Read8(0x1600) == 'h' && memory.Read8(0x1604) == 'o', "sceClibMemcpy result mismatch")) return 15;

    // The audited executable uses 16-byte import slots; patch every function
    // stub and verify its SVC ID plus BX LR/NOP tail.
    std::uint32_t min_stub = 0xFFFFFFFFu, max_stub = 0;
    for (const auto& symbol : kImportSymbols) {
        min_stub = std::min(min_stub, symbol.stub_va);
        max_stub = std::max(max_stub, symbol.stub_va);
    }
    const auto base = min_stub & ~0xFFFu;
    const auto end = (max_stub + 16u + 0xFFFu) & ~0xFFFu;
    std::vector<std::uint8_t> stub_memory(end - base);
    if (!memory.MapRegion(base, stub_memory.size(), stub_memory) || !PatchAuditedImports(memory)) {
        std::cerr << "Could not patch all Vita import stubs\n";
        return 14;
    }
    for (const auto& symbol : kImportSymbols) {
        if (memory.Read32(symbol.stub_va) != (0xEF000000u | symbol.id) ||
            memory.Read32(symbol.stub_va + 4) != 0xE12FFF1Eu ||
            memory.Read32(symbol.stub_va + 8) != 0xE1A00000u ||
            memory.Read32(symbol.stub_va + 12) != 0xE1A00000u) {
            std::cerr << "Bad patched stub at 0x" << std::hex << symbol.stub_va << '\n';
            return 15;
        }
    }

    std::cout << "563 Vita import stubs patched; core libc HLE contracts passed\n";
    return 0;
}
