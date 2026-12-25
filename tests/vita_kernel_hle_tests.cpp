#include "cpu/arm_jit_runtime.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/vita_kernel_hle.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
bool Check(bool value, const char* message) {
    if (!value) std::cerr << message << '\n';
    return value;
}
bool Dispatch(darkz::cpu::ImportDispatcher& dispatcher, std::uint32_t library,
              std::uint32_t nid, darkz::cpu::ImportDispatcher::Registers& regs,
              darkz::cpu::GuestMemory& memory) {
    const auto id = dispatcher.ResolveNid(library, nid);
    return id && dispatcher.Dispatch(*id, regs, memory);
}
}

int main() {
    using namespace darkz::cpu;
    const auto root = std::filesystem::temp_directory_path() / "darkz-vita-hle-contract";
    std::filesystem::create_directories(root);
    {
        std::ofstream file(root / "probe.bin", std::ios::binary | std::ios::trunc);
        file << "VITA";
    }

    GuestMemory memory;
    std::array<std::uint8_t, 0x5000> initial{};
    if (!memory.MapRegion(0x1000u, initial.size(), initial)) return 1;
    memory.Write16(0x2000u, 0x2007u); // movs r0,#7
    memory.Write16(0x2002u, 0x4770u); // bx lr
    const std::string path = "app0:/probe.bin";
    for (std::size_t i = 0; i < path.size(); ++i)
        memory.Write8(0x1100u + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(path[i]));
    memory.Write8(0x1100u + static_cast<std::uint32_t>(path.size()), 0);
    const std::string traversal = "app0:/../escape.bin";
    for (std::size_t i = 0; i < traversal.size(); ++i)
        memory.Write8(0x1180u + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(traversal[i]));
    memory.Write8(0x1180u + static_cast<std::uint32_t>(traversal.size()), 0);
    const std::string format_string = "%s:%d";
    for (std::size_t i = 0; i < format_string.size(); ++i)
        memory.Write8(0x1500u + static_cast<std::uint32_t>(i),
                      static_cast<std::uint8_t>(format_string[i]));
    memory.Write8(0x1500u + static_cast<std::uint32_t>(format_string.size()), 0);
    memory.Write8(0x1600u, 'o'); memory.Write8(0x1601u, 'k'); memory.Write8(0x1602u, 0);
    memory.Write32(0x4F00u, 42u);
    const std::string thread_name = "probe";
    for (std::size_t i = 0; i < thread_name.size(); ++i)
        memory.Write8(0x1400u + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(thread_name[i]));
    memory.Write8(0x1400u + static_cast<std::uint32_t>(thread_name.size()), 0);

    ImportDispatcher dispatcher;
    VitaKernelRuntime kernel(memory, root);
    if (!Check(kernel.Register(dispatcher), "kernel HLE registration failed")) return 2;
    ArmJitRuntime runtime(memory, dispatcher);
    std::uint32_t thread_return{};
    kernel.SetThreadExecutor([&](std::uint32_t entry, std::uint32_t sp, std::uint32_t arg_size,
                                 std::uint32_t arg_ptr, std::uint32_t& result) {
        const bool completed = runtime.RunSubroutine(entry, sp, arg_size, arg_ptr, 1000, result);
        thread_return = result;
        return completed;
    });
    kernel.SetThreadExitRequester([&runtime] { runtime.RequestThreadExit(); });

    ImportDispatcher::Registers regs{};
    regs[0] = 0x1100u; regs[1] = 1u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x6C60AC61u, regs, memory),
               "sceIoOpen was not registered")) return 3;
    const auto fd = regs[0];
    if (!Check(fd >= 3u, "sceIoOpen failed for an in-root asset")) return 4;

    regs = {}; regs[0] = fd; regs[1] = 0x1200u; regs[2] = 4u;
    if (!Check(Dispatch(dispatcher, 0xF2FF276Eu, 0xFDB32293u, regs, memory),
               "sceIoRead was not registered") ||
        !Check(regs[0] == 4u, "sceIoRead returned the wrong byte count") ||
        !Check(memory.Read32(0x1200u) == 0x41544956u, "sceIoRead returned incorrect file data"))
        return 5;

    regs = {}; regs[0] = fd;
    if (!Check(Dispatch(dispatcher, 0xF2FF276Eu, 0xC70B8886u, regs, memory) && regs[0] == 0,
               "sceIoClose failed")) return 6;

    regs = {}; regs[0] = 0x1700u; regs[1] = 32u; regs[2] = 0x1500u;
    regs[3] = 0x1600u; regs[13] = 0x4F00u;
    const auto snprintf_id = dispatcher.ResolveNid(0xCAE9ACE6u, 0x8CBA03D5u);
    std::cerr << "snprintf id=" << (snprintf_id ? *snprintf_id : 0u)
              << " has=" << (snprintf_id && dispatcher.HasHandler(*snprintf_id)) << "\\n";
    const bool snprintf_dispatch = Dispatch(dispatcher, 0xCAE9ACE6u, 0x8CBA03D5u, regs, memory);
    const bool snprintf_ok = snprintf_dispatch &&
               regs[0] == 5u && memory.Read8(0x1700u) == 'o' &&
               memory.Read8(0x1701u) == 'k' && memory.Read8(0x1702u) == ':' &&
               memory.Read8(0x1703u) == '4' && memory.Read8(0x1704u) == '2' &&
               memory.Read8(0x1705u) == 0;
    if (!snprintf_ok) {
        std::cerr << "snprintf debug dispatch=" << snprintf_dispatch
                  << " len=" << regs[0] << " data="
                  << char(memory.Read8(0x1700u)) << char(memory.Read8(0x1701u))
                  << char(memory.Read8(0x1702u)) << char(memory.Read8(0x1703u))
                  << char(memory.Read8(0x1704u)) << " format=" << memory.Read32(0x1500u)
                  << " arg=" << memory.Read32(0x4F00u) << "\\n";
        return 16;
    }

    regs = {}; regs[0] = 7u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xB295EB61u, regs, memory) &&
               memory.IsMapped(regs[0], 4),
               "sceKernelGetTLSAddr did not return a mapped per-thread TLS slot")) return 17;

    regs = {}; regs[0] = 0x1400u; regs[2] = 0;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x8516D040u, regs, memory),
               "sceKernelCreateEventFlag was not registered")) return 18;
    const auto event_uid = regs[0];
    regs = {}; regs[0] = event_uid; regs[1] = 0x4u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0xEC94DFF7u, regs, memory) && regs[0] == 0,
               "sceKernelSetEventFlag failed")) return 19;
    regs = {}; regs[0] = event_uid; regs[1] = 0x4u; regs[2] = 1u; regs[3] = 0x1300u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x83C0E2AFu, regs, memory) &&
               regs[0] == 0 && memory.Read32(0x1300u) == 0x4u,
               "sceKernelWaitEventFlag did not observe the set pattern")) return 20;
    regs = {}; regs[0] = event_uid; regs[1] = 0x4u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x4CB87CA7u, regs, memory) && regs[0] == 0,
               "sceKernelClearEventFlag failed")) return 21;
    regs = {}; regs[0] = event_uid; regs[1] = 0x4u; regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x1FBB0FE1u, regs, memory) &&
               (regs[0] & 0x80000000u) != 0,
               "sceKernelPollEventFlag should report a missing pattern")) return 22;
    regs = {}; regs[0] = event_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x5840162Cu, regs, memory) && regs[0] == 0,
               "sceKernelDeleteEventFlag failed")) return 23;

    regs = {}; regs[0] = 1u;
    if (!Check(Dispatch(dispatcher, 0x03FCF19Du, 0x79A0160Au, regs, memory) && regs[0] == 0,
               "sceSysmoduleLoadModule did not accept the virtual NET module")) return 24;
    regs = {}; regs[0] = 1u;
    if (!Check(Dispatch(dispatcher, 0x03FCF19Du, 0x53099B7Au, regs, memory) && regs[0] == 0,
               "sceSysmoduleIsLoaded did not report the virtual NET module")) return 25;

    regs = {}; regs[0] = 0u; regs[1] = 0x1800u;
    if (!Check(Dispatch(dispatcher, 0x3E4F4A81u, 0x10A2CA25u, regs, memory) &&
               regs[0] == 0 && memory.Read16(0x1804u) == 1919u &&
               memory.Read16(0x1806u) == 1087u,
               "sceTouchGetPanelInfo returned invalid Vita panel geometry")) return 26;
    regs = {}; regs[0] = 0u; regs[1] = 0x1900u; regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0x3E4F4A81u, 0xFF082DF0u, regs, memory) &&
               regs[0] == 1u && memory.Read32(0x190Cu) == 0u,
               "sceTouchPeek did not return a valid empty desktop touch frame")) return 27;
    regs = {}; regs[0] = 0u; regs[1] = 0u;
    if (!Check(Dispatch(dispatcher, 0x3E4F4A81u, 0x1B9C5D14u, regs, memory) && regs[0] == 0,
               "sceTouchSetSamplingState failed")) return 28;
    regs = {}; regs[0] = 0u; regs[1] = 0x1300u;
    if (!Check(Dispatch(dispatcher, 0x3E4F4A81u, 0x26531526u, regs, memory) &&
               regs[0] == 0 && memory.Read32(0x1300u) == 0,
               "sceTouchGetSamplingState failed")) return 29;

    regs = {};
    if (!Check(Dispatch(dispatcher, 0xDC571B3Fu, 0x28034AC9u, regs, memory) && regs[0] == 0,
               "sceMotionStartSampling failed")) return 30;
    regs = {}; regs[0] = 0x1A00u;
    if (!Check(Dispatch(dispatcher, 0xDC571B3Fu, 0xBDB32767u, regs, memory) &&
               regs[0] == 0 && memory.Read32(0x1A0Cu) == 0x3F800000u &&
               memory.Read32(0x1A34u) == 0x3F800000u,
               "sceMotionGetState did not return a valid neutral Vita IMU state")) return 31;
    regs = {};
    if (!Check(Dispatch(dispatcher, 0xDC571B3Fu, 0xAF32CB1Du, regs, memory) && regs[0] == 0,
               "sceMotionStopSampling failed")) return 32;

    regs = {}; regs[0] = 0x1B00u;
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0x23F79274u, regs, memory) &&
               regs[0] == 0 &&
               (static_cast<std::uint64_t>(memory.Read32(0x1B04u)) << 32 |
                memory.Read32(0x1B00u)) > 62135596800000000ull,
               "sceRtcGetCurrentTick did not return a valid Vita epoch tick")) return 33;
    regs = {};
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0x811313B3u, regs, memory) &&
               regs[0] == 1000000u,
               "sceRtcGetTickResolution returned the wrong resolution")) return 34;
    regs = {}; regs[0] = 0x1C00u; regs[1] = 0;
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0x70FDE8F1u, regs, memory) &&
               regs[0] == 0 && memory.Read16(0x1C00u) >= 2025u &&
               memory.Read16(0x1C02u) >= 1u && memory.Read16(0x1C02u) <= 12u,
               "sceRtcGetCurrentClock returned invalid SceDateTime")) return 35;
    regs = {}; regs[0] = 2026u; regs[1] = 12u; regs[2] = 25u;
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0x2F3531EBu, regs, memory) &&
               regs[0] == 5u, "sceRtcGetDayOfWeek returned the wrong weekday")) return 36;
    memory.Write16(0x1D00u, 2026u); memory.Write16(0x1D02u, 12u);
    memory.Write16(0x1D04u, 25u); memory.Write16(0x1D06u, 12u);
    memory.Write16(0x1D08u, 34u); memory.Write16(0x1D0Au, 56u);
    memory.Write32(0x1D0Cu, 123456u);
    regs = {}; regs[0] = 0x1D00u; regs[1] = 0x1D20u;
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0xF2B238E2u, regs, memory) &&
               regs[0] == 0 && memory.Read32(0x1D20u) != 0,
               "sceRtcGetTick failed to convert SceDateTime")) return 37;
    regs = {}; regs[0] = 0x1D00u; regs[1] = 0x1D30u;
    if (!Check(Dispatch(dispatcher, 0x6704D3C6u, 0x8DE6FEB7u, regs, memory) &&
               regs[0] == 0 && memory.Read32(0x1D30u) != 0,
               "sceRtcGetTime_t failed to convert SceDateTime")) return 38;

    regs = {}; regs[0] = 0x1180u; regs[1] = 1u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x6C60AC61u, regs, memory) &&
               (regs[0] & 0x80000000u) != 0,
               "guest path traversal was not rejected")) return 7;

    regs = {}; regs[2] = 0x3000u;
    if (!Check(Dispatch(dispatcher, 0x37FE725Au, 0xB9D5EBDEu, regs, memory),
               "sceKernelAllocMemBlock was not registered")) return 8;
    const auto uid = regs[0];
    if (!Check(uid < 0x80000000u, "sceKernelAllocMemBlock failed")) return 9;
    regs = {}; regs[0] = uid; regs[1] = 0x1300u;
    if (!Check(Dispatch(dispatcher, 0x37FE725Au, 0xB8EF5818u, regs, memory) &&
               regs[0] == 0 && memory.IsMapped(memory.Read32(0x1300u), 0x3000u),
               "sceKernelGetMemBlockBase returned an invalid address")) return 10;
    regs = {}; regs[0] = uid;
    if (!Check(Dispatch(dispatcher, 0x37FE725Au, 0xA91E15EEu, regs, memory) && regs[0] == 0,
               "sceKernelFreeMemBlock failed")) return 11;

    regs = {}; regs[0] = 0x1400u; regs[1] = 0x2001u; regs[2] = 64u; regs[3] = 0x2000u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xC5C11EE7u, regs, memory),
               "sceKernelCreateThread was not registered")) return 12;
    const auto thread_uid = regs[0];
    if (!Check(thread_uid < 0x80000000u, "sceKernelCreateThread failed")) return 13;
    regs = {}; regs[0] = thread_uid;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xF08DE149u, regs, memory) &&
               regs[0] == 0 && thread_return == 7u,
               "sceKernelStartThread did not execute the guest Thumb thread to completion"))
        return 14;
    regs = {}; regs[0] = thread_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x1BBDE3D9u, regs, memory) && regs[0] == 0,
               "sceKernelDeleteThread failed")) return 15;

    std::filesystem::remove_all(root);
    std::cout << "Vita kernel memory, file sandbox and honest thread-HLE contracts passed\n";
    return 0;
}
