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

    // SceCtrl must expose a complete 32-byte Vita pad record from Windows XInput.
    ImportDispatcher::Registers ctrl_regs{};
    ctrl_regs[0] = 0u; ctrl_regs[1] = 0x3800u; ctrl_regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0xD197E3C7u, 0xA9C3CED6u, ctrl_regs, memory) &&
               ctrl_regs[0] == 1u && memory.Read8(0x3810u) <= 1u &&
               memory.Read8(0x3813u) <= 1u && memory.Read32(0x381Cu) == 0u,
               "sceCtrlPeekBufferPositive did not return a valid Vita controller frame"))
        return 98;
    ctrl_regs = {}; ctrl_regs[0] = 0u;
    if (!Check(Dispatch(dispatcher, 0xD197E3C7u, 0xA497B150u, ctrl_regs, memory) &&
               ctrl_regs[0] == 1u, "sceCtrlSetSamplingMode did not return the previous mode"))
        return 99;
    ctrl_regs = {}; ctrl_regs[0] = 1u;
    if (!Check(Dispatch(dispatcher, 0xD197E3C7u, 0xA497B150u, ctrl_regs, memory) &&
               ctrl_regs[0] == 0u, "sceCtrlSetSamplingMode did not restore analog mode"))
        return 100;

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
    // Thread info and wait status expose the completed cooperative guest thread.
    regs = {}; regs[0] = thread_uid; regs[1] = 0x2A00u;
    memory.Write32(0x2A00u, 0x80u);
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x8D9C5461u, regs, memory) &&
               regs[0] == 0u && memory.Read32(0x2A2Cu) == 4u &&
               memory.Read8(0x2A08u) == 'p',
               "sceKernelGetThreadInfo returned incomplete thread state")) return 63;
    regs = {}; regs[0] = thread_uid; regs[1] = 0x2B00u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xDDB395A9u, regs, memory) &&
               regs[0] == 0u && memory.Read32(0x2B00u) == 7u,
               "sceKernelWaitThreadEnd failed for a completed thread")) return 64;

    regs = {}; regs[0] = thread_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x1BBDE3D9u, regs, memory) && regs[0] == 0,
               "sceKernelDeleteThread failed")) return 15;


    // The complete missing SceNet import family must be linked to actual handlers.
    constexpr std::array<std::uint32_t, 36> net_nids{{
        0x023643B7u, 0x04042925u, 0x0424AE26u, 0x065505CAu, 0x06C05518u,
        0x07845128u, 0x11E5B6F6u, 0x1296A94Bu, 0x1ADF9BB1u, 0x1C66A6DBu,
        0x1EB11857u, 0x29822B4Du, 0x338EDC2Eu, 0x3559F098u, 0x38EBBD57u,
        0x45CE337Du, 0x4C30B03Cu, 0x4C8764ACu, 0x52DB31D5u, 0x658B903Bu,
        0x69E50BB5u, 0x6DA29319u, 0x7915CAF3u, 0x7A8DA094u, 0x82DDCF63u,
        0x98839B74u, 0x9FA3207Bu, 0xAFF9FA4Du, 0xB226138Bu, 0xBA652062u,
        0xD2EAA645u, 0xD5EEB048u, 0xE37F34AAu, 0xE3DD8CD9u, 0xF084FCE3u,
        0xF9D102AEu
    }};
    for (const auto nid : net_nids) {
        const auto id = dispatcher.ResolveNid(0x6BF8B2A2u, nid);
        if (!Check(id.has_value() && dispatcher.HasHandler(*id),
                   "an imported SceNet NID has no native handler")) return 70;
    }

    // Pure network byte-order imports preserve the Vita little-endian guest ABI.
    regs = {}; regs[0] = 0x11223344u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x4C30B03Cu, regs, memory) &&
               regs[0] == 0x44332211u, "sceNetHtonl produced an invalid network value")) return 71;
    regs = {}; regs[0] = 0x1234u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x9FA3207Bu, regs, memory) &&
               regs[0] == 0x3412u, "sceNetHtons produced an invalid network value")) return 72;

    const std::string ip_text = "127.0.0.1";
    for (std::size_t i = 0; i < ip_text.size(); ++i)
        memory.Write8(0x3200u + static_cast<std::uint32_t>(i),
                      static_cast<std::uint8_t>(ip_text[i]));
    memory.Write8(0x3200u + static_cast<std::uint32_t>(ip_text.size()), 0u);
    regs = {}; regs[0] = 2u; regs[1] = 0x3200u; regs[2] = 0x3240u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xD5EEB048u, regs, memory) &&
               regs[0] == 1u && memory.Read32(0x3240u) == 0x0100007Fu,
               "sceNetInetPton failed for IPv4 loopback")) return 73;
    regs = {}; regs[0] = 2u; regs[1] = 0x3240u; regs[2] = 0x3280u; regs[3] = 32u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x98839B74u, regs, memory) &&
               regs[0] == 0x3280u && memory.Read8(0x3280u) == '1',
               "sceNetInetNtop failed for IPv4 loopback")) return 74;

    // A real loopback TCP exchange validates SOCKET<->guest-fd translation.
    regs = {}; regs[1] = 2u; regs[2] = 1u; regs[3] = 6u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xF084FCE3u, regs, memory),
               "sceNetSocket failed for the loopback server")) return 75;
    const auto server_fd = regs[0];
    memory.Write16(0x3300u, 2u);
    memory.Write16(0x3302u, 0u);
    memory.Write32(0x3304u, 0x0100007Fu);
    for (std::uint32_t i = 8; i < 16; ++i) memory.Write8(0x3300u + i, 0u);
    regs = {}; regs[0] = server_fd; regs[1] = 0x3300u; regs[2] = 16u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x1296A94Bu, regs, memory) &&
               regs[0] == 0u, "sceNetBind failed on loopback")) return 76;
    regs = {}; regs[0] = server_fd; regs[1] = 2u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x7A8DA094u, regs, memory) &&
               regs[0] == 0u, "sceNetListen failed on loopback")) return 77;
    memory.Write32(0x3320u, 16u);
    regs = {}; regs[0] = server_fd; regs[1] = 0x3340u; regs[2] = 0x3320u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x1C66A6DBu, regs, memory) &&
               regs[0] == 0u && memory.Read16(0x3340u) == 2u &&
               memory.Read16(0x3342u) != 0u,
               "sceNetGetsockname did not return the ephemeral port")) return 78;

    regs = {}; regs[1] = 2u; regs[2] = 1u; regs[3] = 6u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xF084FCE3u, regs, memory),
               "sceNetSocket failed for the loopback client")) return 79;
    const auto client_fd = regs[0];
    regs = {}; regs[0] = client_fd; regs[1] = 0x3340u; regs[2] = 16u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x11E5B6F6u, regs, memory) &&
               regs[0] == 0u, "sceNetConnect failed on loopback")) return 80;
    memory.Write32(0x3360u, 16u);
    regs = {}; regs[0] = server_fd; regs[1] = 0x3380u; regs[2] = 0x3360u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x1ADF9BB1u, regs, memory),
               "sceNetAccept failed on loopback")) return 81;
    const auto accepted_fd = regs[0];

    const std::string payload = "TEST";
    for (std::size_t i = 0; i < payload.size(); ++i)
        memory.Write8(0x3400u + static_cast<std::uint32_t>(i),
                      static_cast<std::uint8_t>(payload[i]));
    regs = {}; regs[0] = client_fd; regs[1] = 0x3400u; regs[2] = 4u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xE3DD8CD9u, regs, memory) &&
               regs[0] == 4u, "sceNetSend failed on loopback")) return 82;
    regs = {}; regs[0] = accepted_fd; regs[1] = 0x3440u; regs[2] = 4u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x023643B7u, regs, memory) &&
               regs[0] == 4u && memory.Read32(0x3440u) == 0x54534554u,
               "sceNetRecv did not return the transmitted loopback bytes")) return 83;

    // Epoll reports readable events with the documented data offset at 0x18.
    const std::string marker = "X";
    memory.Write8(0x3480u, static_cast<std::uint8_t>(marker[0]));
    regs = {}; regs[0] = client_fd; regs[1] = 0x3480u; regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xE3DD8CD9u, regs, memory) &&
               regs[0] == 1u, "second sceNetSend failed")) return 84;
    regs = {}; regs[0] = 0x3500u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xF9D102AEu, regs, memory),
               "sceNetEpollCreate was not registered")) return 85;
    const auto epoll_id = regs[0];
    memory.Write32(0x3540u, 1u);
    memory.Write32(0x3558u, 0x12345678u);
    memory.Write32(0x355Cu, 0x9ABCDEF0u);
    regs = {}; regs[0] = epoll_id; regs[1] = 1u; regs[2] = accepted_fd; regs[3] = 0x3540u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x4C8764ACu, regs, memory) &&
               regs[0] == 0u, "sceNetEpollControl ADD failed")) return 86;
    regs = {}; regs[0] = epoll_id; regs[1] = 0x3580u; regs[2] = 1u; regs[3] = 0u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x45CE337Du, regs, memory) &&
               regs[0] == 1u && memory.Read32(0x3580u) == 1u &&
               memory.Read32(0x3598u) == 0x12345678u &&
               memory.Read32(0x359Cu) == 0x9ABCDEF0u,
               "sceNetEpollWait returned an invalid readable event")) return 87;
    regs = {}; regs[0] = accepted_fd; regs[1] = 0x35C0u; regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x023643B7u, regs, memory) &&
               regs[0] == 1u && memory.Read8(0x35C0u) == 'X',
               "sceNetRecv failed after epoll readiness")) return 88;
    regs = {}; regs[0] = epoll_id;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x7915CAF3u, regs, memory) &&
               regs[0] == 0u, "sceNetEpollDestroy failed")) return 89;

    regs = {}; regs[0] = accepted_fd;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x29822B4Du, regs, memory) &&
               regs[0] == 0u, "accepted socket close failed")) return 90;
    regs = {}; regs[0] = client_fd;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x29822B4Du, regs, memory) &&
               regs[0] == 0u, "client socket close failed")) return 91;
    regs = {}; regs[0] = server_fd;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x29822B4Du, regs, memory) &&
               regs[0] == 0u, "server socket close failed")) return 92;

    // Resolver handles and empty diagnostic capture remain explicit and valid.
    regs = {}; regs[0] = 0u; regs[1] = 0u; regs[2] = 0u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x6DA29319u, regs, memory),
               "sceNetResolverCreate was not registered")) return 93;
    const auto resolver_id = regs[0];
    regs = {}; regs[0] = resolver_id;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x3559F098u, regs, memory) &&
               regs[0] == 0u, "sceNetResolverDestroy failed")) return 94;
    regs = {}; regs[0] = 0u; regs[1] = 0u; regs[2] = 0u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0xAFF9FA4Du, regs, memory),
               "sceNetDumpCreate was not registered")) return 95;
    const auto dump_id = regs[0];
    regs = {}; regs[0] = dump_id; regs[1] = 0x3600u; regs[2] = 16u; regs[3] = 0x3620u;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x04042925u, regs, memory) &&
               regs[0] == 0u && memory.Read32(0x3620u) == 0u,
               "sceNetDumpRead did not report an empty capture")) return 96;
    regs = {}; regs[0] = dump_id;
    if (!Check(Dispatch(dispatcher, 0x6BF8B2A2u, 0x82DDCF63u, regs, memory) &&
               regs[0] == 0u, "sceNetDumpDestroy failed")) return 97;


    // Regular mutex lifecycle and non-blocking contention.
    regs = {}; regs[0] = 0x1400u; regs[1] = 0u; regs[2] = 1u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xED53334Au, regs, memory),
               "sceKernelCreateMutex was not registered")) return 39;
    const auto mutex_uid = regs[0];
    regs = {}; regs[0] = mutex_uid; regs[1] = 1u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x72FC1F54u, regs, memory) &&
               regs[0] == 0u, "sceKernelTryLockMutex failed on an unlocked mutex")) return 40;
    regs = {}; regs[0] = mutex_uid; regs[1] = 1u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x72FC1F54u, regs, memory) &&
               regs[0] == 0x8001000Au, "sceKernelTryLockMutex did not report contention")) return 41;
    regs = {}; regs[0] = mutex_uid; regs[1] = 1u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x1A372EC8u, regs, memory) &&
               regs[0] == 0u, "sceKernelUnlockMutex failed")) return 42;
    regs = {}; regs[0] = mutex_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0xCB78710Du, regs, memory) &&
               regs[0] == 0u, "sceKernelDeleteMutex failed")) return 43;

    // Conditions preserve signals and reject waits that have not been signalled.
    regs = {}; regs[0] = 0x1400u; regs[1] = 0u; regs[2] = 0u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x50572FDAu, regs, memory),
               "sceKernelCreateCond was not registered")) return 44;
    const auto cond_uid = regs[0];
    regs = {}; regs[0] = cond_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x6ED2E2DCu, regs, memory) &&
               regs[0] == 0u, "sceKernelSignalCond failed")) return 45;
    regs = {}; regs[0] = cond_uid;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xC88D44ADu, regs, memory) &&
               regs[0] == 0u, "sceKernelWaitCond failed after a signal")) return 46;
    regs = {}; regs[0] = cond_uid;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xC88D44ADu, regs, memory) &&
               regs[0] == 0x8001000Au, "sceKernelWaitCond fabricated an unsignalled wake")) return 47;
    regs = {}; regs[0] = cond_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x879E6EBDu, regs, memory) &&
               regs[0] == 0u, "sceKernelDeleteCond failed")) return 48;

    // Timer objects use monotonic elapsed time and expose the 64-bit clock.
    regs = {}; regs[0] = 0x1400u; regs[1] = 0u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x2255B2A5u, regs, memory),
               "sceKernelCreateTimer was not registered")) return 49;
    const auto timer_uid = regs[0];
    regs = {}; regs[0] = 0x1400u;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0xB6E286E7u, regs, memory) &&
               regs[0] == timer_uid, "sceKernelOpenTimer did not find the created timer")) return 50;
    regs = {}; regs[0] = timer_uid;
    if (!Check(Dispatch(dispatcher, 0x859A24B1u, 0x48091E0Cu, regs, memory) &&
               regs[0] == 0u, "sceKernelStartTimer failed")) return 51;
    regs = {}; regs[0] = timer_uid; regs[1] = 0x2600u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x381DC300u, regs, memory) &&
               regs[0] == 0u, "sceKernelGetTimerTime failed")) return 52;

    // Caller-owned mspace arena, first-fit allocation and aligned allocation.
    regs = {}; regs[0] = 0x4000u; regs[1] = 0x1000u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x3B9E301Au, regs, memory) &&
               regs[0] == 0x4000u, "sceClibMspaceCreate failed")) return 53;
    const auto mspace = regs[0];
    regs = {}; regs[0] = mspace; regs[1] = 48u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x86EF7680u, regs, memory) &&
               memory.IsMapped(regs[0], 48u), "sceClibMspaceMalloc failed")) return 54;
    const auto allocation = regs[0];
    regs = {}; regs[0] = mspace; regs[1] = 64u; regs[2] = 32u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x3C847D57u, regs, memory) &&
               regs[0] % 64u == 0u && memory.IsMapped(regs[0], 32u),
               "sceClibMspaceMemalign did not honour alignment")) return 55;
    const auto aligned_allocation = regs[0];
    regs = {}; regs[0] = mspace; regs[1] = allocation;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x9C56B4D1u, regs, memory) &&
               regs[0] == 0u, "sceClibMspaceFree failed")) return 56;
    regs = {}; regs[0] = mspace; regs[1] = aligned_allocation;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x9C56B4D1u, regs, memory) &&
               regs[0] == 0u, "sceClibMspaceFree failed for aligned block")) return 57;
    regs = {}; regs[0] = mspace;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xAE1A21ECu, regs, memory) &&
               regs[0] == 0u, "sceClibMspaceDestroy failed")) return 58;

    // Directory API returns the Vita 32-bit SceIoDirent layout (0x160 bytes).
    regs = {}; regs[0] = 0x1100u;
    const std::string root_path = "app0:/";
    for (std::size_t i = 0; i < root_path.size(); ++i)
        memory.Write8(0x1100u + static_cast<std::uint32_t>(i),
                      static_cast<std::uint8_t>(root_path[i]));
    memory.Write8(0x1100u + static_cast<std::uint32_t>(root_path.size()), 0u);
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0xA9283DD0u, regs, memory),
               "sceIoDopen was not registered")) return 59;
    const auto directory_fd = regs[0];
    regs = {}; regs[0] = directory_fd; regs[1] = 0x2800u;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x9C8B6624u, regs, memory) &&
               regs[0] == 1u && memory.Read8(0x2858u) != 0u,
               "sceIoDread did not emit a directory entry")) return 60;
    regs = {}; regs[0] = directory_fd;
    if (!Check(Dispatch(dispatcher, 0xF2FF276Eu, 0x422A221Au, regs, memory) &&
               regs[0] == 0u, "sceIoDclose failed")) return 61;

    // mkdir is confined by the same app0 asset-root canonicalization.
    const std::string mkdir_path = "app0:/kernel-hle-created";
    for (std::size_t i = 0; i < mkdir_path.size(); ++i)
        memory.Write8(0x2900u + static_cast<std::uint32_t>(i),
                      static_cast<std::uint8_t>(mkdir_path[i]));
    memory.Write8(0x2900u + static_cast<std::uint32_t>(mkdir_path.size()), 0u);
    regs = {}; regs[0] = 0x2900u; regs[1] = 0x1FFu;
    if (!Check(Dispatch(dispatcher, 0xCAE9ACE6u, 0x9670D39Fu, regs, memory) &&
               regs[0] == 0u &&
               std::filesystem::is_directory(root / "kernel-hle-created"),
               "sceIoMkdir failed inside the asset root")) return 62;
    std::filesystem::remove_all(root / "kernel-hle-created");

    std::filesystem::remove_all(root);
    std::cout << "Vita kernel memory, file sandbox and honest thread-HLE contracts passed\n";
    return 0;
}
