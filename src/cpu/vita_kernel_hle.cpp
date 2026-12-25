#include "cpu/vita_kernel_hle.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <ctime>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <limits>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Xinput.h>
#endif

namespace darkz::cpu {
namespace {
constexpr std::uint32_t SceCtrl = 0xD197E3C7u;
constexpr std::uint32_t SceLibKernel = 0xCAE9ACE6u;
constexpr std::uint32_t SceThreadmgr = 0x859A24B1u;
constexpr std::uint32_t SceSysmem = 0x37FE725Au;
constexpr std::uint32_t SceProcessmgr = 0x2DD91812u;
constexpr std::uint32_t SceIofilemgr = 0xF2FF276Eu;
constexpr std::uint32_t SceAppUtil = 0x48E01D74u;
constexpr std::uint32_t SceCommonDialog = 0xE537816Cu;
constexpr std::uint32_t SceNet = 0x6BF8B2A2u;
constexpr std::uint32_t SceNetErrorEFAULT = 0x8041010Eu;
constexpr std::uint32_t SceNetErrorENOTSOCK = 0x80410126u;
constexpr std::uint32_t SceNetErrorENOBUFS = 0x80410137u;
constexpr std::uint32_t SceNetErrorEINVAL = 0x80410116u;
constexpr std::uint32_t SceNetErrorEAFNOSUPPORT = 0x8041012Fu;
constexpr std::uint32_t SceNetErrorENETDOWN = 0x80410132u;
constexpr std::uint32_t SceNetErrorENOTSUP = 0x80410156u;
constexpr std::uint32_t SceNpBasic = 0x605BA760u;
constexpr std::uint32_t SceNetCtl = 0xC6083AE1u;
constexpr std::uint32_t SceSsl = 0xCAF5F2E9u;
constexpr std::uint32_t SceHttp = 0xE8F15CDEu;
constexpr std::uint32_t SceNpManager = 0xD8835093u;
constexpr std::uint32_t SceNpUtility = 0x7B47D9CFu;
constexpr std::uint32_t SceNpTus = 0xAE84BDEAu;
constexpr std::uint32_t MaxIoBytes = 64u * 1024u * 1024u;
constexpr std::uint32_t MaxCString = 4096u;
constexpr std::uint32_t PageSize = 0x1000u;

std::uint32_t NegativeErrno(int value) {
    return static_cast<std::uint32_t>(-value);
}

#ifdef _WIN32
std::uint32_t MapWsaError(int error) {
    switch (error) {
    case 0: return 0;
    case WSAEWOULDBLOCK: return 0x80410123u;
    case WSAEINPROGRESS: return 0x80410124u;
    case WSAEALREADY: return 0x80410125u;
    case WSAENOTSOCK: return 0x80410126u;
    case WSAEDESTADDRREQ: return 0x80410127u;
    case WSAEMSGSIZE: return 0x80410128u;
    case WSAEPROTOTYPE: return 0x80410129u;
    case WSAENOPROTOOPT: return 0x8041012Au;
    case WSAEPROTONOSUPPORT: return 0x8041012Bu;
    case WSAESOCKTNOSUPPORT: return 0x8041012Cu;
    case WSAEOPNOTSUPP: return 0x8041012Du;
    case WSAEAFNOSUPPORT: return 0x8041012Fu;
    case WSAEADDRINUSE: return 0x80410130u;
    case WSAEADDRNOTAVAIL: return 0x80410131u;
    case WSAENETDOWN: return 0x80410132u;
    case WSAENETUNREACH: return 0x80410133u;
    case WSAENETRESET: return 0x80410134u;
    case WSAECONNABORTED: return 0x80410135u;
    case WSAECONNRESET: return 0x80410136u;
    case WSAENOBUFS: return 0x80410137u;
    case WSAEISCONN: return 0x80410138u;
    case WSAENOTCONN: return 0x80410139u;
    case WSAESHUTDOWN: return 0x8041013Au;
    case WSAETIMEDOUT: return 0x8041013Cu;
    case WSAECONNREFUSED: return 0x8041013Du;
    case WSAEHOSTDOWN: return 0x80410140u;
    case WSAEHOSTUNREACH: return 0x80410141u;
    case WSAEINVAL: return 0x80410116u;
    case WSAEFAULT: return 0x8041010Eu;
    default: return 0x8041014Eu; // SCE_NET_ERROR_ENOSYS
    }
}
#endif
}

VitaKernelRuntime::VitaKernelRuntime(GuestMemory& memory,
                                     std::filesystem::path asset_root)
    : memory_(memory), asset_root_(std::move(asset_root)) {
#ifdef _WIN32
    WSADATA winsock_data{};
    winsock_started_ = WSAStartup(MAKEWORD(2, 2), &winsock_data) == 0;
#endif
    std::error_code ec;
    if (asset_root_.empty()) asset_root_ = std::filesystem::current_path(ec);
    asset_root_ = std::filesystem::weakly_canonical(asset_root_, ec);
    if (ec) asset_root_ = std::filesystem::absolute(asset_root_).lexically_normal();
}

VitaKernelRuntime::~VitaKernelRuntime() {
#ifdef _WIN32
    for (const auto& [guest_fd, native_socket] : net_sockets_) {
        (void)guest_fd;
        closesocket(static_cast<SOCKET>(native_socket));
    }
    net_sockets_.clear();
    if (winsock_started_) WSACleanup();
#endif
}

void VitaKernelRuntime::SetModules(std::vector<VitaKernelModuleInfo> modules) {
    modules_ = std::move(modules);
}

bool VitaKernelRuntime::ReadCString(std::uint32_t address, std::string& value) const {
    value.clear();
    if (address == 0) return false;
    for (std::uint32_t i = 0; i < MaxCString; ++i) {
        const auto current = static_cast<std::uint64_t>(address) + i;
        if (current > 0xFFFFFFFFull ||
            !memory_.IsMapped(static_cast<std::uint32_t>(current), 1)) return false;
        const auto ch = memory_.Read8(static_cast<std::uint32_t>(current));
        if (ch == 0) return true;
        value.push_back(static_cast<char>(ch));
    }
    return false;
}

std::filesystem::path VitaKernelRuntime::ResolveGuestPath(const std::string& guest_path) const {
    if (guest_path.empty()) return {};
    std::string relative = guest_path;
    std::replace(relative.begin(), relative.end(), '\\', '/');
    const auto mount = relative.find(":/");
    if (mount != std::string::npos) relative.erase(0, mount + 2);
    else if (relative.find(':') != std::string::npos) return {};
    while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());

    const std::filesystem::path rel(relative);
    for (const auto& part : rel)
        if (part == ".." || part == ".") return {};

    const auto candidate = (asset_root_ / rel).lexically_normal();
    const auto within = candidate.lexically_relative(asset_root_);
    if (within.empty() || (!within.empty() && *within.begin() == "..")) return {};
    return candidate;
}

std::string VitaKernelRuntime::FormatGuest(
    const ImportDispatcher::Registers& registers, std::uint32_t format_address,
    std::uint32_t first_argument_register, std::uint32_t stack_pointer) const {
    std::string format;
    if (!ReadCString(format_address, format)) return {};
    std::string output;
    std::uint32_t argument_index = 0;
    auto next_argument = [&]() -> std::uint32_t {
        const auto reg = first_argument_register + argument_index++;
        if (reg <= 3) return registers[reg];
        const auto stack_offset = static_cast<std::uint64_t>(reg - 4) * 4;
        const auto address = static_cast<std::uint64_t>(stack_pointer) + stack_offset;
        if (address > 0xFFFFFFFFull ||
            !memory_.IsMapped(static_cast<std::uint32_t>(address), 4)) return 0;
        return memory_.Read32(static_cast<std::uint32_t>(address));
    };

    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 >= format.size()) {
            output.push_back(format[i]);
            continue;
        }
        ++i;
        if (format[i] == '%') { output.push_back('%'); continue; }
        bool left = false, zero = false;
        while (i < format.size()) {
            if (format[i] == '-') left = true;
            else if (format[i] == '0') zero = true;
            else if (format[i] != '+' && format[i] != ' ' && format[i] != '#') break;
            ++i;
        }
        int width = 0;
        while (i < format.size() && format[i] >= '0' && format[i] <= '9')
            width = std::min(128, width * 10 + (format[i++] - '0'));
        int precision = -1;
        if (i < format.size() && format[i] == '.') {
            precision = 0; ++i;
            while (i < format.size() && format[i] >= '0' && format[i] <= '9')
                precision = std::min(128, precision * 10 + (format[i++] - '0'));
        }
        while (i < format.size() && (format[i] == 'h' || format[i] == 'l' ||
               format[i] == 'z' || format[i] == 't' || format[i] == 'j' ||
               format[i] == 'L')) ++i;
        if (i >= format.size()) break;
        const char spec = format[i];
        const auto argument = next_argument();
        std::ostringstream value;
        value << (left ? std::left : std::right);
        if (width > 0) value << std::setw(width);
        if (zero && !left) value << std::setfill('0');
        switch (spec) {
        case 's': {
            std::string text;
            if (!ReadCString(argument, text)) text = "(null)";
            if (precision >= 0 && static_cast<int>(text.size()) > precision)
                text.resize(static_cast<std::size_t>(precision));
            value << text;
            break;
        }
        case 'c': value << static_cast<char>(argument & 0xFFu); break;
        case 'd': case 'i': value << static_cast<std::int32_t>(argument); break;
        case 'u': value << argument; break;
        case 'x': value << std::hex << std::nouppercase << argument; break;
        case 'X': value << std::hex << std::uppercase << argument; break;
        case 'p': value << "0x" << std::hex << argument; break;
        case 'f': case 'F': value << "[float-arg-unavailable]"; break;
        default: value << '%' << spec; break;
        }
        output += value.str();
    }
    return output;
}


std::string VitaKernelRuntime::FormatGuestVaList(
    std::uint32_t format_address, std::uint32_t va_list_address) const {
    std::string format;
    if (!ReadCString(format_address, format) || va_list_address == 0) return {};
    std::uint64_t cursor = va_list_address;
    const auto read_word = [this, &cursor]() -> std::uint32_t {
        if (cursor > 0xFFFFFFFFull ||
            !memory_.IsMapped(static_cast<std::uint32_t>(cursor), 4u)) return 0;
        const auto value = memory_.Read32(static_cast<std::uint32_t>(cursor));
        cursor += 4u;
        return value;
    };
    std::string output;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 >= format.size()) {
            output.push_back(format[i]);
            continue;
        }
        ++i;
        if (format[i] == '%') { output.push_back('%'); continue; }
        bool left = false, zero = false, plus = false;
        while (i < format.size()) {
            if (format[i] == '-') left = true;
            else if (format[i] == '0') zero = true;
            else if (format[i] == '+') plus = true;
            else if (format[i] == ' ' || format[i] == '#') {}
            else break;
            ++i;
        }
        int width = 0;
        while (i < format.size() && format[i] >= '0' && format[i] <= '9')
            width = std::min(128, width * 10 + (format[i++] - '0'));
        int precision = -1;
        if (i < format.size() && format[i] == '.') {
            precision = 0; ++i;
            while (i < format.size() && format[i] >= '0' && format[i] <= '9')
                precision = std::min(128, precision * 10 + (format[i++] - '0'));
        }
        bool wide = false;
        if (i < format.size() && format[i] == 'l') {
            wide = true;
            ++i;
            if (i < format.size() && format[i] == 'l') ++i;
        } else if (i < format.size() && (format[i] == 'h' || format[i] == 'z' ||
                   format[i] == 't' || format[i] == 'j' || format[i] == 'L')) {
            ++i;
            if (i < format.size() && format[i] == 'h') ++i;
        }
        if (i >= format.size()) break;
        const char spec = format[i];
        std::ostringstream value;
        value << (left ? std::left : std::right);
        if (width > 0) value << std::setw(width);
        if (zero && !left) value << std::setfill('0');
        if (plus) value << std::showpos;
        switch (spec) {
        case 's': {
            std::string text;
            if (!ReadCString(read_word(), text)) text = "(null)";
            if (precision >= 0 && static_cast<int>(text.size()) > precision)
                text.resize(static_cast<std::size_t>(precision));
            value << text;
            break;
        }
        case 'c': value << static_cast<char>(read_word() & 0xFFu); break;
        case 'd': case 'i': {
            if (wide) {
                const auto low = read_word();
                const auto high = read_word();
                const auto raw = (static_cast<std::uint64_t>(high) << 32) | low;
                value << static_cast<std::int64_t>(raw);
            } else {
                value << static_cast<std::int32_t>(read_word());
            }
            break;
        }
        case 'u': case 'x': case 'X': {
            std::uint64_t raw = read_word();
            if (wide) raw |= static_cast<std::uint64_t>(read_word()) << 32;
            if (spec == 'x') value << std::hex << std::nouppercase << raw;
            else if (spec == 'X') value << std::hex << std::uppercase << raw;
            else value << raw;
            break;
        }
        case 'p': value << "0x" << std::hex << read_word(); break;
        case 'f': case 'F': {
            cursor = (cursor + 7u) & ~std::uint64_t{7u};
            const auto low = read_word();
            const auto high = read_word();
            const auto raw = (static_cast<std::uint64_t>(high) << 32) | low;
            value << std::bit_cast<double>(raw);
            break;
        }
        default:
            value << '%' << spec;
            break;
        }
        output += value.str();
    }
    return output;
}

std::uint32_t VitaKernelRuntime::AllocateMemBlock(std::uint32_t size) {
    if (size == 0 || size > 64u * 1024u * 1024u) return ErrorInvalid;
    const auto aligned = (static_cast<std::uint64_t>(size) + PageSize - 1) &
                         ~(static_cast<std::uint64_t>(PageSize) - 1);
    if (aligned > std::numeric_limits<std::uint32_t>::max()) return ErrorNoMemory;

    for (unsigned attempt = 0; attempt < 4096; ++attempt) {
        const auto base = next_guest_base_;
        const auto end = static_cast<std::uint64_t>(base) + aligned;
        if (end > 0x70000000ull) return ErrorNoMemory;
        next_guest_base_ = static_cast<std::uint32_t>(end);
        if (!memory_.MapRegion(base, static_cast<std::size_t>(aligned))) continue;
        const auto uid = next_uid_++;
        mem_blocks_.emplace(uid, MemBlock{base, static_cast<std::uint32_t>(aligned)});
        return uid;
    }
    return ErrorNoMemory;
}

std::uint32_t VitaKernelRuntime::OpenFile(const std::string& path, std::uint32_t flags) {
    const auto resolved = ResolveGuestPath(path);
    if (resolved.empty()) return NegativeErrno(EACCES);

    const auto access = flags & 3u;
    const bool readable = access == 1u || access == 3u || access == 0u;
    const bool writable = access == 2u || access == 3u;
    if (!readable && !writable) return NegativeErrno(EINVAL);

    std::ios::openmode mode = std::ios::binary;
    if (readable) mode |= std::ios::in;
    if (writable) mode |= std::ios::out;
    const bool create = (flags & 0x0200u) != 0;
    const bool truncate = (flags & 0x0400u) != 0;
    const bool append = (flags & 0x0100u) != 0;
    if (create && writable && !readable) mode |= std::ios::out;
    if (truncate) mode |= std::ios::trunc;
    if (append) mode |= std::ios::app;

    FileHandle handle{};
    handle.readable = readable;
    handle.writable = writable;
    handle.stream.open(resolved, mode);
    if (!handle.stream.is_open() && create && writable) {
        std::ofstream create_file(resolved, std::ios::binary | std::ios::app);
        create_file.close();
        handle.stream.clear();
        handle.stream.open(resolved, mode);
    }
    if (!handle.stream.is_open()) return NegativeErrno(errno == 0 ? ENOENT : errno);
    const auto fd = next_fd_++;
    files_.emplace(fd, std::move(handle));
    return fd;
}

std::uint32_t VitaKernelRuntime::ReadFile(std::uint32_t fd, std::uint32_t destination,
                                          std::uint32_t size) {
    const auto it = files_.find(fd);
    if (it == files_.end() || !it->second.readable) return NegativeErrno(EBADF);
    if (size > MaxIoBytes || !memory_.IsMapped(destination, size)) return NegativeErrno(EFAULT);
    std::vector<char> buffer(size);
    it->second.stream.read(buffer.data(), static_cast<std::streamsize>(size));
    const auto count = static_cast<std::uint32_t>(it->second.stream.gcount());
    if (it->second.stream.bad()) return NegativeErrno(EIO);
    for (std::uint32_t i = 0; i < count; ++i)
        if (!memory_.Write8(destination + i, static_cast<std::uint8_t>(buffer[i])))
            return NegativeErrno(EFAULT);
    if (it->second.stream.eof()) it->second.stream.clear(it->second.stream.rdstate() & ~std::ios::eofbit);
    return count;
}

std::uint32_t VitaKernelRuntime::WriteFile(std::uint32_t fd, std::uint32_t source,
                                           std::uint32_t size) {
    const auto it = files_.find(fd);
    if (it == files_.end() || !it->second.writable) return NegativeErrno(EBADF);
    if (size > MaxIoBytes || !memory_.IsMapped(source, size)) return NegativeErrno(EFAULT);
    std::vector<char> buffer(size);
    for (std::uint32_t i = 0; i < size; ++i)
        buffer[i] = static_cast<char>(memory_.Read8(source + i));
    it->second.stream.write(buffer.data(), static_cast<std::streamsize>(size));
    if (!it->second.stream) return NegativeErrno(EIO);
    return size;
}

std::uint64_t VitaKernelRuntime::ElapsedMicroseconds() const {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - epoch_).count());
}

bool VitaKernelRuntime::Register(ImportDispatcher& dispatcher) {
    const auto add = [this, &dispatcher](std::uint32_t library, std::uint32_t nid,
                                        ImportDispatcher::Handler handler) {
        return dispatcher.RegisterNid(library, nid, std::move(handler)).has_value();
    };
    bool ok = true;

    // SceCtrl uses the 32-byte Vita SceCtrlData layout. XInput supplies the
    // physical Windows controller, keeping the Vita game-facing ABI native.
    ok = add(SceCtrl, 0xA497B150u, [this](auto& r, auto&) {
        const auto requested = r[0];
        if (requested > 2u) { r[0] = ErrorInvalid; return; }
        const auto previous = controller_sampling_mode_;
        controller_sampling_mode_ = requested;
        r[0] = previous;
    }) && ok;
    ok = add(SceCtrl, 0xA9C3CED6u, [this](auto& r, auto& m) {
        const auto port = r[0];
        const auto destination = r[1];
        const auto count = r[2];
        if (port != 0u || count == 0u || count > 64u ||
            !m.IsMapped(destination, static_cast<std::size_t>(count) * 0x20u)) {
            r[0] = ErrorInvalid;
            return;
        }

        std::uint32_t buttons = 0;
        std::uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
        std::uint8_t lt = 0, rt = 0;
#ifdef _WIN32
        XINPUT_STATE state{};
        DWORD input_status = 1u;
        for (DWORD user_index = 0; user_index < XUSER_MAX_COUNT; ++user_index) {
            if (XInputGetState(user_index, &state) == 0) {
                input_status = 0u;
                break;
            }
        }
        if (input_status == 0u) {
            const auto& pad = state.Gamepad;
            const auto pressed = [&pad](WORD flag) {
                return (pad.wButtons & flag) != 0;
            };
            if (pressed(XINPUT_GAMEPAD_BACK)) buttons |= 0x00000001u; // SELECT
            if (pressed(XINPUT_GAMEPAD_LEFT_THUMB)) buttons |= 0x00000002u; // L3
            if (pressed(XINPUT_GAMEPAD_RIGHT_THUMB)) buttons |= 0x00000004u; // R3
            if (pressed(XINPUT_GAMEPAD_START)) buttons |= 0x00000008u;
            if (pressed(XINPUT_GAMEPAD_DPAD_UP)) buttons |= 0x00000010u;
            if (pressed(XINPUT_GAMEPAD_DPAD_RIGHT)) buttons |= 0x00000020u;
            if (pressed(XINPUT_GAMEPAD_DPAD_DOWN)) buttons |= 0x00000040u;
            if (pressed(XINPUT_GAMEPAD_DPAD_LEFT)) buttons |= 0x00000080u;
            if (pressed(XINPUT_GAMEPAD_LEFT_SHOULDER)) buttons |= 0x00000400u;
            if (pressed(XINPUT_GAMEPAD_RIGHT_SHOULDER)) buttons |= 0x00000800u;
            if (pressed(XINPUT_GAMEPAD_Y)) buttons |= 0x00001000u; // TRIANGLE
            if (pressed(XINPUT_GAMEPAD_B)) buttons |= 0x00002000u; // CIRCLE
            if (pressed(XINPUT_GAMEPAD_A)) buttons |= 0x00004000u; // CROSS
            if (pressed(XINPUT_GAMEPAD_X)) buttons |= 0x00008000u; // SQUARE

            const auto axis = [](SHORT value) -> std::uint8_t {
                const auto shifted = static_cast<std::int32_t>(value) + 32768;
                return static_cast<std::uint8_t>((shifted * 255 + 32767) / 65535);
            };
            lx = axis(pad.sThumbLX);
            ly = axis(static_cast<SHORT>(-static_cast<std::int32_t>(pad.sThumbLY)));
            rx = axis(pad.sThumbRX);
            ry = axis(static_cast<SHORT>(-static_cast<std::int32_t>(pad.sThumbRY)));
            lt = pad.bLeftTrigger;
            rt = pad.bRightTrigger;
            if (lt >= XINPUT_GAMEPAD_TRIGGER_THRESHOLD) buttons |= 0x00000100u;
            if (rt >= XINPUT_GAMEPAD_TRIGGER_THRESHOLD) buttons |= 0x00000200u;
        }
#endif
        const auto timestamp = ElapsedMicroseconds();
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto address = destination + i * 0x20u;
            m.Write64(address, timestamp);
            m.Write32(address + 8u, buttons);
            m.Write8(address + 12u, controller_sampling_mode_ == 0u ? 128u : lx);
            m.Write8(address + 13u, controller_sampling_mode_ == 0u ? 128u : ly);
            m.Write8(address + 14u, controller_sampling_mode_ == 0u ? 128u : rx);
            m.Write8(address + 15u, controller_sampling_mode_ == 0u ? 128u : ry);
            m.Write8(address + 16u, (buttons & 0x10u) ? 1u : 0u);
            m.Write8(address + 17u, (buttons & 0x20u) ? 1u : 0u);
            m.Write8(address + 18u, (buttons & 0x40u) ? 1u : 0u);
            m.Write8(address + 19u, (buttons & 0x80u) ? 1u : 0u);
            m.Write8(address + 20u, lt);
            m.Write8(address + 21u, rt);
            m.Write8(address + 22u, (buttons & 0x400u) ? 1u : 0u);
            m.Write8(address + 23u, (buttons & 0x800u) ? 1u : 0u);
            m.Write8(address + 24u, (buttons & 0x1000u) ? 1u : 0u);
            m.Write8(address + 25u, (buttons & 0x2000u) ? 1u : 0u);
            m.Write8(address + 26u, (buttons & 0x4000u) ? 1u : 0u);
            m.Write8(address + 27u, (buttons & 0x8000u) ? 1u : 0u);
            m.Write32(address + 28u, 0u);
        }
        r[0] = count;
    }) && ok;

    if (main_tls_base_ == 0) {
        main_tls_uid_ = AllocateMemBlock(0x1000u);
        if ((main_tls_uid_ & 0x80000000u) == 0) {
            const auto tls = mem_blocks_.find(main_tls_uid_);
            if (tls != mem_blocks_.end()) {
                main_tls_base_ = tls->second.base;
                current_tls_base_ = main_tls_base_;
            }
        }
    }

    // Sysmodule IDs are virtualized by the host runtime. The original Fios2
    // and Ult PRXs are already loaded; NET is exposed as an offline shim.
    ok = add(0x03FCF19Du, 0x79A0160Au, [this](auto& r, auto&) {
        const auto id = r[0];
        if (id == 0x0001u || id == 0x0006u || id == 0x0007u ||
            id == 0x0008u || id == 0x0010u) {
            sysmodules_loaded_.insert(id);
            r[0] = 0;
        } else {
            r[0] = 0x805A1000u; // SCE_SYSMODULE_ERROR_INVALID_VALUE
        }
    }) && ok;
    ok = add(0x03FCF19Du, 0x53099B7Au, [this](auto& r, auto&) {
        r[0] = sysmodules_loaded_.contains(r[0]) ? 0u : 0x805A1001u;
    }) && ok;
    ok = add(0x03FCF19Du, 0x31D87805u, [this](auto& r, auto&) {
        const auto id = r[0];
        if (id == 0x0007u || id == 0x0010u) { r[0] = ErrorBusy; return; }
        r[0] = sysmodules_loaded_.erase(id) ? 0u : 0x805A1001u;
    }) && ok;

    // Kernel time and main-thread identity.
    ok = add(SceLibKernel, 0x0FB972F9u, [](auto& r, auto&) { r[0] = 1; }) && ok;
    ok = add(SceLibKernel, 0xB110C123u, [this](auto& r, auto&) {
        const auto us = ElapsedMicroseconds(); r[0] = static_cast<std::uint32_t>(us);
        r[1] = static_cast<std::uint32_t>(us >> 32);
    }) && ok;
    ok = add(SceLibKernel, 0xE9F973B1u, [this](auto& r, auto&) {
        r[0] = static_cast<std::uint32_t>(ElapsedMicroseconds());
    }) && ok;
    ok = add(SceLibKernel, 0x4C4672BFu, [this](auto& r, auto&) {
        r[0] = static_cast<std::uint32_t>(ElapsedMicroseconds());
        r[1] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x023EAA62u, [this](auto& r, auto&) {
        std::string text; r[0] = ReadCString(r[0], text) ? 0u : ErrorInvalid;
    }) && ok;
    ok = add(SceLibKernel, 0x15E2A45Du, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceLibKernel, 0x7595D9AAu, [this](auto& r, auto&) {
        process_exit_requested_ = true; r[0] = 0;
    }) && ok;

    // Lightweight mutexes/conditions are keyed by their Vita work-area address.
    ok = add(SceLibKernel, 0xDA6EC8EFu, [this](auto& r, auto& m) {
        const auto work = r[0];
        if (!m.IsMapped(work, 4)) { r[0] = ErrorInvalid; return; }
        lw_mutexes_[work] = r[3] != 0;
        m.Write32(work, work);
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x46E7BE7Bu, [this](auto& r, auto&) {
        const auto it = lw_mutexes_.find(r[0]);
        if (it == lw_mutexes_.end()) { r[0] = ErrorInvalid; return; }
        if (it->second) { r[0] = ErrorBusy; return; }
        it->second = true; r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0xA6A2C915u, [this](auto& r, auto&) {
        const auto it = lw_mutexes_.find(r[0]);
        if (it == lw_mutexes_.end() || r[1] == 0u) { r[0] = ErrorInvalid; return; }
        if (it->second) { r[0] = ErrorBusy; return; }
        it->second = true; r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x120AFC8Cu, [this](auto& r, auto&) {
        const auto it = lw_mutexes_.find(r[0]);
        if (it == lw_mutexes_.end() || !it->second) { r[0] = ErrorInvalid; return; }
        it->second = false; r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x244E76D2u, [this](auto& r, auto&) {
        r[0] = lw_mutexes_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;

    ok = add(SceLibKernel, 0x48C7EAE6u, [this](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4)) { r[0] = ErrorInvalid; return; }
        lw_conditions_[r[0]] = true; m.Write32(r[0], r[0]); r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x721F6CB3u, [this](auto& r, auto&) {
        r[0] = lw_conditions_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;
    ok = add(SceLibKernel, 0xE1878282u, [this](auto& r, auto&) {
        r[0] = lw_conditions_.contains(r[0]) ? ErrorBusy : ErrorInvalid;
    }) && ok;
    ok = add(SceLibKernel, 0xE5241A0Cu, [this](auto& r, auto&) {
        r[0] = lw_conditions_.contains(r[0]) ? 0u : ErrorInvalid;
    }) && ok;

    // Thread metadata and lifecycle. StartThread is deliberately unsupported
    // until the cooperative guest-thread scheduler can execute the saved context.
    ok = add(SceLibKernel, 0xC5C11EE7u, [this](auto& r, auto& m) {
        const auto entry = r[1];
        auto stack_size = r[3];
        if (entry == 0) { r[0] = ErrorInvalid; return; }
        if (stack_size == 0) stack_size = 0x4000u;
        const auto uid = next_uid_++;
        const auto stack_uid = AllocateMemBlock(stack_size);
        const auto block = mem_blocks_.find(stack_uid);
        if ((stack_uid & 0x80000000u) != 0 || block == mem_blocks_.end()) { r[0] = ErrorNoMemory; return; }
        const auto tls_uid = AllocateMemBlock(0x1000u);
        const auto tls = mem_blocks_.find(tls_uid);
        if ((tls_uid & 0x80000000u) != 0 || tls == mem_blocks_.end()) {
            memory_.UnmapRegion(block->second.base); mem_blocks_.erase(block);
            r[0] = ErrorNoMemory; return;
        }
        GuestThread thread{};
        thread.entry = entry; thread.stack_base = block->second.base;
        thread.stack_size = block->second.size; thread.tls_uid = tls_uid;
        thread.tls_base = tls->second.base;
        ReadCString(r[0], thread.name);
        thread.priority = r[2];
        threads_.emplace(uid, thread);
        r[0] = uid;
        (void)m;
    }) && ok;
    ok = add(SceLibKernel, 0xF08DE149u, [this](auto& r, auto&) {
        const auto it = threads_.find(r[0]);
        if (it == threads_.end()) { r[0] = ErrorInvalid; return; }
        if (!thread_executor_) { r[0] = NegativeErrno(ENOSYS); return; }
        std::uint32_t exit_code{};
        const auto previous_tls = current_tls_base_;
        const auto previous_thread = current_thread_uid_;
        current_tls_base_ = it->second.tls_base;
        current_thread_uid_ = r[0];
        const auto stack_pointer = it->second.stack_base + it->second.stack_size - 16u;
        const bool completed = thread_executor_(it->second.entry, stack_pointer, r[1], r[2], exit_code);
        current_tls_base_ = previous_tls;
        current_thread_uid_ = previous_thread;
        if (!completed) { r[0] = NegativeErrno(ENOSYS); return; }
        it->second.started = true;
        it->second.completed = true;
        it->second.exit_code = exit_code;
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x1BBDE3D9u, [this](auto& r, auto&) {
        const auto it = threads_.find(r[0]);
        if (it == threads_.end()) { r[0] = ErrorInvalid; return; }
        const auto stack_base = it->second.stack_base;
        const auto tls_base = it->second.tls_base;
        for (auto block = mem_blocks_.begin(); block != mem_blocks_.end();) {
            if (block->second.base == stack_base || block->second.base == tls_base) {
                memory_.UnmapRegion(block->second.base);
                block = mem_blocks_.erase(block);
            } else ++block;
        }
        threads_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x0C8A38E1u, [this](auto& r, auto&) {
        if (!thread_exit_requester_) { r[0] = NegativeErrno(ENOSYS); return; }
        thread_exit_requester_();
    }) && ok;
    ok = add(SceThreadmgr, 0x4B675D05u, [](auto& r, auto&) {
        constexpr std::uint32_t MaxDelayUs = 10000000u;
        if (r[0] != 0) std::this_thread::sleep_for(
            std::chrono::microseconds(std::min(r[0], MaxDelayUs)));
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x9DCB4B7Au, [](auto& r, auto&) { r[0] = 1; }) && ok;
    ok = add(SceThreadmgr, 0xF4EE4FA9u, [this](auto& r, auto&) {
        const auto us = ElapsedMicroseconds(); r[0] = static_cast<std::uint32_t>(us);
        r[1] = static_cast<std::uint32_t>(us >> 32);
    }) && ok;
    ok = add(SceThreadmgr, 0x01414F0Bu, [](auto& r, auto&) { r[0] = 64; }) && ok;
    ok = add(SceThreadmgr, 0xBD0139F2u, [this](auto& r, auto&) {
        r[0] = (r[0] == 1 || threads_.contains(r[0])) ? 0u : ErrorInvalid;
    }) && ok;

    // Real-time clock compatibility for the SceRtcUser library.
    constexpr std::uint32_t SceRtcUser = 0x6704D3C6u;
    constexpr std::int64_t VitaEpochOffsetUs = 62135596800000000ll;
    const auto write_datetime = [](GuestMemory& m, std::uint32_t out,
                                   const std::tm& tm, std::uint32_t microseconds) {
        if (!m.IsMapped(out, 0x10u)) return false;
        m.Write16(out + 0, static_cast<std::uint16_t>(tm.tm_year + 1900));
        m.Write16(out + 2, static_cast<std::uint16_t>(tm.tm_mon + 1));
        m.Write16(out + 4, static_cast<std::uint16_t>(tm.tm_mday));
        m.Write16(out + 6, static_cast<std::uint16_t>(tm.tm_hour));
        m.Write16(out + 8, static_cast<std::uint16_t>(tm.tm_min));
        m.Write16(out + 10, static_cast<std::uint16_t>(tm.tm_sec));
        m.Write32(out + 12, microseconds);
        return true;
    };
    const auto date_to_unix_us = [](GuestMemory& m, std::uint32_t address)
        -> std::optional<std::int64_t> {
        if (!m.IsMapped(address, 0x10u)) return std::nullopt;
        const auto year = m.Read16(address + 0);
        const auto month = m.Read16(address + 2);
        const auto day = m.Read16(address + 4);
        const auto hour = m.Read16(address + 6);
        const auto minute = m.Read16(address + 8);
        const auto second = m.Read16(address + 10);
        const auto micro = m.Read32(address + 12);
        const std::chrono::year_month_day ymd{
            std::chrono::year{static_cast<int>(year)},
            std::chrono::month{month}, std::chrono::day{day}};
        if (!ymd.ok() || hour > 23 || minute > 59 || second > 60 || micro >= 1000000)
            return std::nullopt;
        const auto days = std::chrono::sys_days{ymd}.time_since_epoch();
        const auto total = std::chrono::duration_cast<std::chrono::microseconds>(days).count() +
            static_cast<std::int64_t>(hour) * 3600000000ll +
            static_cast<std::int64_t>(minute) * 60000000ll +
            static_cast<std::int64_t>(second) * 1000000ll + micro;
        return total;
    };
    ok = add(SceRtcUser, 0x23F79274u, [](auto& r, auto& m) {
        constexpr std::int64_t EpochOffset = 62135596800000000ll;
        const auto address = r[0];
        if (!m.IsMapped(address, 8)) { r[0] = 0x80251001u; return; }
        const auto unix_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto tick = static_cast<std::uint64_t>(unix_us + EpochOffset);
        m.Write32(address, static_cast<std::uint32_t>(tick));
        m.Write32(address + 4, static_cast<std::uint32_t>(tick >> 32));
        r[0] = 0;
    }) && ok;
    ok = add(SceRtcUser, 0x811313B3u, [](auto& r, auto&) { r[0] = 1000000u; }) && ok;
    ok = add(SceRtcUser, 0x70FDE8F1u, [write_datetime](auto& r, auto& m) {
        const auto now = std::chrono::system_clock::now() +
            std::chrono::minutes(static_cast<std::int32_t>(r[1]));
        const auto epoch = now.time_since_epoch();
        const auto sec = std::chrono::duration_cast<std::chrono::seconds>(epoch);
        const auto micro = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(epoch - sec).count());
        const auto time = std::chrono::system_clock::to_time_t(
            std::chrono::system_clock::time_point{sec});
        const auto* tm = std::gmtime(&time);
        if (!tm || !write_datetime(m, r[0], *tm, micro)) { r[0] = 0x80251001u; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceRtcUser, 0x0572EDDCu, [write_datetime](auto& r, auto& m) {
        const auto now = std::chrono::system_clock::now();
        const auto epoch = now.time_since_epoch();
        const auto sec = std::chrono::duration_cast<std::chrono::seconds>(epoch);
        const auto micro = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(epoch - sec).count());
        const auto time = std::chrono::system_clock::to_time_t(
            std::chrono::system_clock::time_point{sec});
        const auto* tm = std::localtime(&time);
        if (!tm || !write_datetime(m, r[0], *tm, micro)) { r[0] = 0x80251001u; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceRtcUser, 0x2F3531EBu, [](auto& r, auto&) {
        const std::chrono::year_month_day ymd{
            std::chrono::year{static_cast<int>(r[0])},
            std::chrono::month{r[1]}, std::chrono::day{r[2]}};
        if (!ymd.ok()) { r[0] = 0x80251000u; return; }
        r[0] = std::chrono::weekday{std::chrono::sys_days{ymd}}.c_encoding();
    }) && ok;
    ok = add(SceRtcUser, 0x8DE6FEB7u, [date_to_unix_us](auto& r, auto& m) {
        const auto unix_us = date_to_unix_us(m, r[0]);
        if (!unix_us || !m.IsMapped(r[1], 4)) { r[0] = 0x80251001u; return; }
        m.Write32(r[1], static_cast<std::uint32_t>(*unix_us / 1000000));
        r[0] = 0;
    }) && ok;
    ok = add(SceRtcUser, 0xF2B238E2u, [date_to_unix_us](auto& r, auto& m) {
        const auto unix_us = date_to_unix_us(m, r[0]);
        if (!unix_us || !m.IsMapped(r[1], 8)) { r[0] = 0x80251001u; return; }
        const auto tick = static_cast<std::uint64_t>(*unix_us + 62135596800000000ll);
        m.Write32(r[1], static_cast<std::uint32_t>(tick));
        m.Write32(r[1] + 4, static_cast<std::uint32_t>(tick >> 32));
        r[0] = 0;
    }) && ok;
    ok = add(SceRtcUser, 0x1282C436u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 8) || !m.IsMapped(r[1], 8)) { r[0] = 0x80251001u; return; }
        const auto low = m.Read32(r[0]); const auto high = m.Read32(r[0] + 4);
        m.Write32(r[1], low); m.Write32(r[1] + 4, high); r[0] = 0;
    }) && ok;

    // AppUtil initializes Vita application-scoped services. The desktop host
    // has no system dialogs or Vita savedata UI; initialization/shutdown are
    // successful no-ops so the game can continue through its own boot path.
    ok = add(SceAppUtil, 0xDAFFE671u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceAppUtil, 0xB220B00Bu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceAppUtil, 0xEE85804Du, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceAppUtil, 0x9651B941u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceAppUtil, 0xB5EDCBFFu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceAppUtil, 0xC560E716u, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // TUS is the PSN title-user-storage service. Only lifecycle is stubbed;
    // data reads/writes return unsupported until an explicit local save model exists.
    ok = add(SceNpTus, 0xB2141F8Du, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpTus, 0x7EDC33B3u, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // NP lookup/utility modules have no server in offline mode. Their
    // initialization and shutdown paths are safe no-ops.
    ok = add(SceNpUtility, 0x9246A673u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpUtility, 0x0158B61Bu, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // NP manager remains explicitly offline. Lifecycle and callback polling
    // work, while service-state queries return the disconnected state.
    ok = add(SceNpManager, 0x04D9F484u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpManager, 0x19E40AE1u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpManager, 0x3B0AE9A9u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpManager, 0x54060DF6u, [](auto& r, auto& m) {
        if (!m.Write32(r[0], 0u)) { r[0] = 0x80551603u; return; }
        r[0] = 0;
    }) && ok;

    // HTTP subsystem lifecycle is exposed for compatibility; actual HTTP
    // requests are not fabricated by this offline runtime.
    ok = add(SceHttp, 0x214926D9u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceHttp, 0xC9076666u, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // TLS library lifecycle is available, but no remote TLS service is
    // simulated. Certificate operations remain unsupported until needed.
    ok = add(SceSsl, 0x3C733316u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceSsl, 0x03CE6E3Au, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // NetCtl exposes an explicitly disconnected desktop state. Init/term
    // succeed, but GetState never reports an Internet connection that isn't present.
    ok = add(SceNetCtl, 0x495CA1DBu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNetCtl, 0xCD188648u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNetCtl, 0x6D26AC68u, [](auto& r, auto& m) {
        if (!m.Write32(r[0], 0u)) { r[0] = 0x80410104u; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceNetCtl, 0x6B20EC02u, [](auto& r, auto& m) {
        if (r[1] != 0 && !m.Write32(r[1], 0u)) { r[0] = 0x80410104u; return; }
        r[0] = 0;
    }) && ok;

    // PSN social services are unavailable in this offline Windows port.
    // Initialize/terminate/callback pump are no-ops; no online presence is faked.
    ok = add(SceNpBasic, 0xEFB91A99u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpBasic, 0x389BCB3Bu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNpBasic, 0x20146AECu, [](auto& r, auto&) { r[0] = 0; }) && ok;

    // Network bootstrap is present for local/offline execution. The runtime
    // does not fabricate remote services; network initialization itself succeeds.
    // SceNet is deliberately offline in this desktop port. Register the full
    // import family so the game can initialize and query byte-order/address
    // helpers, while socket/DNS operations receive Vita's honest ENETDOWN code.
    const auto net_down = [](auto& r, auto&) { r[0] = SceNetErrorENETDOWN; };
    const auto net_unsupported = [](auto& r, auto&) { r[0] = SceNetErrorENOTSUP; };
    const auto swap16 = [](std::uint32_t value) {
        return ((value & 0xFFu) << 8u) | ((value >> 8u) & 0xFFu);
    };
    const auto swap32 = [](std::uint32_t value) {
        return ((value & 0x000000FFu) << 24u) |
               ((value & 0x0000FF00u) << 8u) |
               ((value & 0x00FF0000u) >> 8u) |
               ((value & 0xFF000000u) >> 24u);
    };
    ok = add(SceNet, 0x4C30B03Cu, [swap32](auto& r, auto&) { r[0] = swap32(r[0]); }) && ok; // htonl
    ok = add(SceNet, 0xD2EAA645u, [swap32](auto& r, auto&) { r[0] = swap32(r[0]); }) && ok; // ntohl
    ok = add(SceNet, 0x9FA3207Bu, [swap16](auto& r, auto&) { r[0] = swap16(r[0] & 0xFFFFu); }) && ok; // htons
    ok = add(SceNet, 0x07845128u, [swap16](auto& r, auto&) { r[0] = swap16(r[0] & 0xFFFFu); }) && ok; // ntohs
    ok = add(SceNet, 0x12C19209u, [swap32](auto& r, auto&) {
        const std::uint64_t value = (static_cast<std::uint64_t>(r[1]) << 32u) | r[0];
        const std::uint64_t swapped =
            (static_cast<std::uint64_t>(swap32(static_cast<std::uint32_t>(value))) << 32u) |
            swap32(static_cast<std::uint32_t>(value >> 32u));
        r[0] = static_cast<std::uint32_t>(swapped);
        r[1] = static_cast<std::uint32_t>(swapped >> 32u);
    }) && ok;
    ok = add(SceNet, 0xFB3336A6u, [swap32](auto& r, auto&) {
        const std::uint64_t value = (static_cast<std::uint64_t>(r[1]) << 32u) | r[0];
        const std::uint64_t swapped =
            (static_cast<std::uint64_t>(swap32(static_cast<std::uint32_t>(value))) << 32u) |
            swap32(static_cast<std::uint32_t>(value >> 32u));
        r[0] = static_cast<std::uint32_t>(swapped);
        r[1] = static_cast<std::uint32_t>(swapped >> 32u);
    }) && ok;
    ok = add(SceNet, 0xD5EEB048u, [this](auto& r, auto& m) {
        const auto family = r[0];
        const auto text_address = r[1];
        const auto output = r[2];
        if (family != 2u) { r[0] = SceNetErrorEAFNOSUPPORT; return; }
        if (!m.IsMapped(output, 4u)) { r[0] = SceNetErrorEFAULT; return; }
        std::string text;
        if (!ReadCString(text_address, text) || text.size() > 15u) {
            r[0] = SceNetErrorEFAULT; return;
        }
        std::array<std::uint8_t, 4> octets{};
        std::size_t start = 0;
        for (std::size_t i = 0; i < octets.size(); ++i) {
            const auto end = text.find('.', start);
            const auto stop = end == std::string::npos ? text.size() : end;
            if (stop == start || (i != 3 && end == std::string::npos) ||
                (i == 3 && end != std::string::npos)) {
                r[0] = 0; return;
            }
            unsigned value = 0;
            const auto first = text.data() + start;
            const auto last = text.data() + stop;
            const auto parsed = std::from_chars(first, last, value);
            if (parsed.ec != std::errc{} || parsed.ptr != last || value > 255u) {
                r[0] = 0; return;
            }
            octets[i] = static_cast<std::uint8_t>(value);
            start = stop + 1u;
        }
        for (std::uint32_t i = 0; i < 4u; ++i) m.Write8(output + i, octets[i]);
        r[0] = 1;
    }) && ok;
    ok = add(SceNet, 0x98839B74u, [this](auto& r, auto& m) {
        const auto family = r[0];
        const auto source = r[1];
        const auto destination = r[2];
        const auto size = r[3];
        if (family != 2u) { r[0] = 0; return; }
        if (!m.IsMapped(source, 4u) || !m.IsMapped(destination, size)) {
            r[0] = 0; return;
        }
        const auto text = std::to_string(m.Read8(source)) + "." +
                          std::to_string(m.Read8(source + 1u)) + "." +
                          std::to_string(m.Read8(source + 2u)) + "." +
                          std::to_string(m.Read8(source + 3u));
        if (text.size() + 1u > size) { r[0] = 0; return; }
        for (std::size_t i = 0; i < text.size(); ++i)
            m.Write8(destination + static_cast<std::uint32_t>(i),
                     static_cast<std::uint8_t>(text[i]));
        m.Write8(destination + static_cast<std::uint32_t>(text.size()), 0);
        r[0] = destination;
    }) && ok;
    ok = add(SceNet, 0xE37F34AAu, [this](auto& r, auto&) {
        if (net_errno_va_ == 0) {
            const auto uid = AllocateMemBlock(0x1000u);
            const auto it = mem_blocks_.find(uid);
            if ((uid & 0x80000000u) != 0 || it == mem_blocks_.end()) {
                r[0] = 0; return;
            }
            net_errno_va_ = it->second.base;
            memory_.Write32(net_errno_va_, SceNetErrorENETDOWN);
        }
        r[0] = net_errno_va_;
    }) && ok;

#ifdef _WIN32
    const auto socket_for = [this](std::uint32_t guest_fd) -> SOCKET {
        const auto it = net_sockets_.find(guest_fd);
        return it == net_sockets_.end() ? INVALID_SOCKET
            : static_cast<SOCKET>(it->second);
    };
    const auto new_guest_fd = [this](SOCKET socket) -> std::uint32_t {
        if (socket == INVALID_SOCKET || next_net_fd_ == 0u) return 0u;
        const auto id = next_net_fd_++;
        net_sockets_[id] = static_cast<std::uintptr_t>(socket);
        return id;
    };
    const auto read_sockaddr4 = [this](std::uint32_t pointer, std::uint32_t length,
                                      sockaddr_in& address) -> bool {
        if (length < 16u || !memory_.IsMapped(pointer, 16u)) return false;
        const auto family = memory_.Read16(pointer);
        if (family != 2u) return false;
        address = {};
        address.sin_family = AF_INET;
        address.sin_port = memory_.Read16(pointer + 2u);
        address.sin_addr.s_addr = memory_.Read32(pointer + 4u);
        return true;
    };
    const auto write_sockaddr4 = [this](std::uint32_t pointer,
                                       std::uint32_t length_pointer,
                                       const sockaddr_in& address) -> bool {
        if (!memory_.IsMapped(pointer, 16u) ||
            !memory_.IsMapped(length_pointer, 4u)) return false;
        memory_.Write16(pointer, 2u);
        memory_.Write16(pointer + 2u, address.sin_port);
        memory_.Write32(pointer + 4u, address.sin_addr.s_addr);
        memory_.Write64(pointer + 8u, 0u);
        memory_.Write32(length_pointer, 16u);
        return true;
    };

    ok = add(SceNet, 0xF084FCE3u, [this, new_guest_fd](auto& r, auto&) {
        if (!winsock_started_) { r[0] = SceNetErrorENETDOWN; return; }
        const auto family = r[1] == 2u ? AF_INET :
            (r[1] == 28u ? AF_INET6 : 0);
        const auto type = r[2] == 1u ? SOCK_STREAM :
            (r[2] == 2u ? SOCK_DGRAM : 0);
        if (family == 0 || type == 0) { r[0] = SceNetErrorEAFNOSUPPORT; return; }
        const SOCKET socket = ::socket(family, type, static_cast<int>(r[3]));
        if (socket == INVALID_SOCKET) { r[0] = MapWsaError(WSAGetLastError()); return; }
        const auto guest_fd = new_guest_fd(socket);
        r[0] = guest_fd ? guest_fd : SceNetErrorENOBUFS;
    }) && ok;

    ok = add(SceNet, 0x1296A94Bu, [socket_for, read_sockaddr4](auto& r, auto& m) {
        const SOCKET socket = socket_for(r[0]);
        sockaddr_in address{};
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        if (!read_sockaddr4(r[1], r[2], address)) { r[0] = SceNetErrorEFAULT; return; }
        r[0] = ::bind(socket, reinterpret_cast<const sockaddr*>(&address),
                      static_cast<int>(sizeof(address))) == 0
            ? 0u : MapWsaError(WSAGetLastError());
    }) && ok;
    ok = add(SceNet, 0x7A8DA094u, [socket_for](auto& r, auto&) {
        const SOCKET socket = socket_for(r[0]);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        r[0] = ::listen(socket, static_cast<int>(r[1])) == 0
            ? 0u : MapWsaError(WSAGetLastError());
    }) && ok;
    ok = add(SceNet, 0x1C66A6DBu, [socket_for, write_sockaddr4](auto& r, auto&) {
        const SOCKET socket = socket_for(r[0]);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        sockaddr_in address{};
        int length = sizeof(address);
        if (getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            r[0] = MapWsaError(WSAGetLastError()); return;
        }
        r[0] = write_sockaddr4(r[1], r[2], address) ? 0u : SceNetErrorEFAULT;
    }) && ok;
    ok = add(SceNet, 0x11E5B6F6u, [socket_for, read_sockaddr4](auto& r, auto&) {
        const SOCKET socket = socket_for(r[0]);
        sockaddr_in address{};
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        if (!read_sockaddr4(r[1], r[2], address)) { r[0] = SceNetErrorEFAULT; return; }
        r[0] = ::connect(socket, reinterpret_cast<const sockaddr*>(&address),
                         static_cast<int>(sizeof(address))) == 0
            ? 0u : MapWsaError(WSAGetLastError());
    }) && ok;
    ok = add(SceNet, 0x1ADF9BB1u, [this, socket_for, new_guest_fd, write_sockaddr4](auto& r, auto&) {
        const SOCKET socket = socket_for(r[0]);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        sockaddr_in address{};
        int length = sizeof(address);
        const SOCKET accepted = accept(socket, reinterpret_cast<sockaddr*>(&address), &length);
        if (accepted == INVALID_SOCKET) { r[0] = MapWsaError(WSAGetLastError()); return; }
        const auto guest_fd = new_guest_fd(accepted);
        if (!guest_fd) { closesocket(accepted); r[0] = SceNetErrorENOBUFS; return; }
        if (r[1] != 0u && r[2] != 0u && !write_sockaddr4(r[1], r[2], address)) {
            closesocket(accepted); net_sockets_.erase(guest_fd);
            r[0] = SceNetErrorEFAULT; return;
        }
        r[0] = guest_fd;
    }) && ok;
    ok = add(SceNet, 0xE3DD8CD9u, [this, socket_for](auto& r, auto& m) {
        const SOCKET socket = socket_for(r[0]);
        const auto length = std::min<std::uint32_t>(r[2], 1024u * 1024u);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        if (!m.IsMapped(r[1], length)) { r[0] = SceNetErrorEFAULT; return; }
        std::vector<char> buffer(length);
        for (std::uint32_t i = 0; i < length; ++i) buffer[i] = static_cast<char>(m.Read8(r[1] + i));
        const int sent = send(socket, buffer.data(), static_cast<int>(length), static_cast<int>(r[3]));
        r[0] = sent >= 0 ? static_cast<std::uint32_t>(sent) : MapWsaError(WSAGetLastError());
    }) && ok;
    ok = add(SceNet, 0x023643B7u, [this, socket_for](auto& r, auto& m) {
        const SOCKET socket = socket_for(r[0]);
        const auto length = std::min<std::uint32_t>(r[2], 1024u * 1024u);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        if (!m.IsMapped(r[1], length)) { r[0] = SceNetErrorEFAULT; return; }
        std::vector<char> buffer(length);
        const int received = recv(socket, buffer.data(), static_cast<int>(length), static_cast<int>(r[3]));
        if (received < 0) { r[0] = MapWsaError(WSAGetLastError()); return; }
        for (int i = 0; i < received; ++i)
            m.Write8(r[1] + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(buffer[static_cast<std::size_t>(i)]));
        r[0] = static_cast<std::uint32_t>(received);
    }) && ok;
    ok = add(SceNet, 0x29822B4Du, [this, socket_for](auto& r, auto&) {
        const SOCKET socket = socket_for(r[0]);
        if (socket == INVALID_SOCKET) { r[0] = SceNetErrorENOTSOCK; return; }
        const int result = closesocket(socket);
        net_sockets_.erase(r[0]);
        r[0] = result == 0 ? 0u : MapWsaError(WSAGetLastError());
    }) && ok;

    // SceNet epoll compatibility: only read/write readiness is exposed.
    ok = add(SceNet, 0xF9D102AEu, [this](auto& r, auto&) {
        const auto id = next_net_fd_++;
        net_epolls_.emplace(id, std::unordered_map<std::uint32_t, NetEpollWatch>{});
        r[0] = id;
    }) && ok;
    ok = add(SceNet, 0x4C8764ACu, [this](auto& r, auto& m) {
        const auto epoll = net_epolls_.find(r[0]);
        if (epoll == net_epolls_.end()) { r[0] = SceNetErrorEINVAL; return; }
        const auto operation = r[1];
        const auto fd = r[2];
        if (operation == 3u) {
            epoll->second.erase(fd); r[0] = 0; return;
        }
        if (!net_sockets_.contains(fd) || !m.IsMapped(r[3], 0x20u)) {
            r[0] = SceNetErrorEINVAL; return;
        }
        NetEpollWatch watch{};
        watch.events = m.Read32(r[3]);
        watch.data = m.Read64(r[3] + 0x18u);
        if (operation == 1u) epoll->second.emplace(fd, watch);
        else if (operation == 2u) epoll->second[fd] = watch;
        else { r[0] = SceNetErrorEINVAL; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceNet, 0x45CE337Du, [this](auto& r, auto& m) {
        const auto epoll = net_epolls_.find(r[0]);
        const auto output = r[1], maximum = r[2];
        const auto timeout = static_cast<std::int32_t>(r[3]);
        if (epoll == net_epolls_.end() || maximum == 0u || maximum > 64u ||
            !m.IsMapped(output, static_cast<std::size_t>(maximum) * 0x20u)) {
            r[0] = SceNetErrorEINVAL; return;
        }
        std::vector<WSAPOLLFD> pollers;
        std::vector<std::pair<std::uint32_t, NetEpollWatch>> watches;
        pollers.reserve(epoll->second.size());
        watches.reserve(epoll->second.size());
        for (const auto& [fd, watch] : epoll->second) {
            const auto socket = net_sockets_.find(fd);
            if (socket == net_sockets_.end()) continue;
            WSAPOLLFD poller{};
            poller.fd = static_cast<SOCKET>(socket->second);
            if ((watch.events & 1u) != 0u) poller.events |= POLLRDNORM;
            if ((watch.events & 4u) != 0u) poller.events |= POLLWRNORM;
            pollers.push_back(poller);
            watches.emplace_back(fd, watch);
        }
        int ready = 0;
        const int wait_ms = timeout < 0 ? 3000 : std::min(timeout, 3000);
        if (!pollers.empty()) ready = WSAPoll(pollers.data(), static_cast<ULONG>(pollers.size()), wait_ms);
        if (ready == SOCKET_ERROR) { r[0] = MapWsaError(WSAGetLastError()); return; }
        std::uint32_t written = 0;
        for (std::size_t i = 0; i < pollers.size() && written < maximum; ++i) {
            const auto flags = pollers[i].revents;
            std::uint32_t ready_mask = 0;
            if ((flags & (POLLRDNORM | POLLHUP | POLLERR | POLLNVAL)) != 0) ready_mask |= 1u;
            if ((flags & (POLLWRNORM | POLLERR | POLLNVAL)) != 0) ready_mask |= 4u;
            ready_mask &= watches[i].second.events;
            if (ready_mask == 0) continue;
            const auto target = output + written * 0x20u;
            m.Write32(target, ready_mask);
            m.Write32(target + 4u, 0u);
            m.Write32(target + 8u, 0u);
            m.Write32(target + 12u, 0u);
            m.Write32(target + 16u, 0u);
            m.Write32(target + 20u, 0u);
            m.Write64(target + 0x18u, watches[i].second.data);
            ++written;
        }
        r[0] = written;
    }) && ok;
    ok = add(SceNet, 0x7915CAF3u, [this](auto& r, auto&) {
        const auto erased = net_epolls_.erase(r[0]);
        r[0] = erased ? 0u : SceNetErrorEINVAL;
    }) && ok;

    // Resolver/dump handles are local bookkeeping objects only. Actual DNS and
    // packet capture are not faked as successful online services.
    ok = add(SceNet, 0x6DA29319u, [this](auto& r, auto&) {
        const auto id = next_net_fd_++;
        net_resolvers_.insert(id);
        r[0] = id;
    }) && ok;
    ok = add(SceNet, 0x3559F098u, [this](auto& r, auto&) {
        r[0] = net_resolvers_.erase(r[0]) ? 0u : SceNetErrorEINVAL;
    }) && ok;
    ok = add(SceNet, 0xAFF9FA4Du, [this](auto& r, auto&) {
        const auto id = next_net_fd_++;
        net_dumps_.insert(id);
        r[0] = id;
    }) && ok;
    ok = add(SceNet, 0x04042925u, [this](auto& r, auto& m) {
        if (!net_dumps_.contains(r[0]) || !m.IsMapped(r[3], 4u)) {
            r[0] = SceNetErrorEINVAL; return;
        }
        m.Write32(r[3], 0u);
        r[0] = 0;
    }) && ok;
    ok = add(SceNet, 0x82DDCF63u, [this](auto& r, auto&) {
        r[0] = net_dumps_.erase(r[0]) ? 0u : SceNetErrorEINVAL;
    }) && ok;

    // Remaining online-only network imports fail with explicit ENETDOWN.
    constexpr std::array<std::uint32_t, 13> offline_net_nids{{
        0x06C05518u, 0x0424AE26u, 0x1EB11857u, 0x38EBBD57u,
        0x065505CAu, 0xBA652062u, 0x52DB31D5u, 0xB226138Bu,
        0x69E50BB5u, 0x338EDC2Eu, 0x658B903Bu, 0x04042925u, 0xAFF9FA4Du
    }};
    for (const auto nid : offline_net_nids) {
        // Dump create/read were registered above; skip duplicate bindings.
        if (nid == 0x04042925u || nid == 0xAFF9FA4Du) continue;
        ok = add(SceNet, nid, net_down) && ok;
    }
#else
    constexpr std::array<std::uint32_t, 36> unsupported_net_nids{{
        0x023643B7u, 0x04042925u, 0x0424AE26u, 0x065505CAu, 0x06C05518u,
        0x07845128u, 0x11E5B6F6u, 0x1296A94Bu, 0x1ADF9BB1u, 0x1C66A6DBu,
        0x1EB11857u, 0x29822B4Du, 0x338EDC2Eu, 0x3559F098u, 0x38EBBD57u,
        0x45CE337Du, 0x4C30B03Cu, 0x4C8764ACu, 0x52DB31D5u, 0x658B903Bu,
        0x69E50BB5u, 0x6DA29319u, 0x7915CAF3u, 0x7A8DA094u, 0x82DDCF63u,
        0x98839B74u, 0x9FA3207Bu, 0xAFF9FA4Du, 0xB226138Bu, 0xBA652062u,
        0xD2EAA645u, 0xD5EEB048u, 0xE37F34AAu, 0xE3DD8CD9u, 0xF084FCE3u,
        0xF9D102AEu
    }};
    for (const auto nid : unsupported_net_nids)
        ok = add(SceNet, nid, [](auto& r, auto&) { r[0] = SceNetErrorENETDOWN; }) && ok;
#endif

    // Net stack init/term expose an offline, empty local stack, never a live PSN.
    ok = add(SceNet, 0xEB03E265u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceNet, 0xEA3CC286u, [](auto& r, auto&) { r[0] = 0; }) && ok;

    ok = add(SceAppUtil, 0x5DFB9CA0u, [](auto& r, auto& m) {
        if (!m.Write32(r[1], 0u)) { r[0] = 0x80550003u; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceAppUtil, 0x6E6AA267u, [](auto& r, auto& m) {
        if (r[2] == 0 || !m.IsMapped(r[1], r[2])) { r[0] = 0x80550003u; return; }
        m.Write8(r[1], 0); r[0] = 0;
    }) && ok;

    // No Vita system dialogs exist on Windows. CommonDialog's pump/config
    // entry points are harmless no-ops; IsRunning reports no active dialog.
    ok = add(SceCommonDialog, 0x90530F2Fu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceCommonDialog, 0xBECD35C8u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceCommonDialog, 0x043A353Eu, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceCommonDialog, 0xD4C37375u, [](auto& r, auto&) { r[0] = 0xFFFFFFFFu; }) && ok;

    // Motion sensor shim. A desktop has no Vita IMU; provide a stable neutral
    // orientation with gravity on +Z and an identity rotation matrix.
    constexpr std::uint32_t SceMotion = 0xDC571B3Fu;
    ok = add(SceMotion, 0x0FD2CDA2u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceMotion, 0x28034AC9u, [this](auto& r, auto&) {
        motion_sampling_ = true; r[0] = 0;
    }) && ok;
    ok = add(SceMotion, 0xAF32CB1Du, [this](auto& r, auto&) {
        motion_sampling_ = false; r[0] = 0;
    }) && ok;
    ok = add(SceMotion, 0xBDB32767u, [this](auto& r, auto& m) {
        constexpr std::uint32_t StateSize = 0xF8u;
        const auto out = r[0];
        if (!m.IsMapped(out, StateSize)) { r[0] = 0x80360200u; return; }
        for (std::uint32_t i = 0; i < StateSize; i += 4) m.Write32(out + i, 0);
        const auto us = ElapsedMicroseconds();
        m.Write32(out + 0, static_cast<std::uint32_t>(us));
        m.Write32(out + 4, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 8, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 12, std::bit_cast<std::uint32_t>(1.0f));
        m.Write32(out + 40, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 44, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 48, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 52, std::bit_cast<std::uint32_t>(1.0f));
        for (std::uint32_t i = 0; i < 4; ++i) {
            m.Write32(out + 56 + (i * 4 + i) * 4, std::bit_cast<std::uint32_t>(1.0f));
            m.Write32(out + 120 + (i * 4 + i) * 4, std::bit_cast<std::uint32_t>(1.0f));
        }
        m.Write32(out + 188, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 192, std::bit_cast<std::uint32_t>(0.0f));
        m.Write32(out + 196, std::bit_cast<std::uint32_t>(1.0f));
        m.Write32(out + 200, static_cast<std::uint32_t>(us));
        m.Write32(out + 204, static_cast<std::uint32_t>(us >> 32));
        m.Write8(out + 244, 1u); // SCE_MOTION_MAGFIELD_UNUSED
        r[0] = 0;
    }) && ok;

    // Vita front/back touch panels. The desktop target has no physical Vita
    // touch controller, so reads return valid empty frames and panel geometry.
    constexpr std::uint32_t SceTouch = 0x3E4F4A81u;
    ok = add(SceTouch, 0x10A2CA25u, [](auto& r, auto& m) {
        if (r[0] > 1u || !m.IsMapped(r[1], 0x30u)) { r[0] = 0x80350001u; return; }
        const auto out = r[1];
        m.Write16(out + 0, 0); m.Write16(out + 2, 0);
        m.Write16(out + 4, 1919); m.Write16(out + 6, 1087);
        m.Write16(out + 8, 0); m.Write16(out + 10, 0);
        m.Write16(out + 12, 1919); m.Write16(out + 14, 1087);
        m.Write8(out + 16, 0); m.Write8(out + 17, 128);
        for (std::uint32_t i = 18; i < 0x30; ++i) m.Write8(out + i, 0);
        r[0] = 0;
    }) && ok;
    const auto touch_read = [](auto& r, auto& m) {
        constexpr std::uint32_t TouchDataSize = 0x90u;
        if (r[0] > 1u || r[2] == 0 || r[2] > 8u ||
            !m.IsMapped(r[1], static_cast<std::size_t>(r[2]) * TouchDataSize)) {
            r[0] = 0x80350001u; return;
        }
        for (std::uint32_t frame = 0; frame < r[2]; ++frame) {
            const auto base = r[1] + frame * TouchDataSize;
            for (std::uint32_t i = 0; i < TouchDataSize; i += 4) m.Write32(base + i, 0);
            m.Write32(base + 12, 0); // reportNum = 0
        }
        r[0] = 1;
    };
    ok = add(SceTouch, 0xFF082DF0u, touch_read) && ok;
    ok = add(SceTouch, 0x169A1D58u, touch_read) && ok;
    ok = add(SceTouch, 0x1B9C5D14u, [this](auto& r, auto&) {
        if (r[0] > 1u || r[1] > 1u) { r[0] = 0x80350001u; return; }
        touch_sampling_state_[r[0]] = r[1]; r[0] = 0;
    }) && ok;
    ok = add(SceTouch, 0x26531526u, [this](auto& r, auto& m) {
        if (r[0] > 1u || !m.Write32(r[1], touch_sampling_state_[r[0]])) {
            r[0] = 0x80350001u; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceTouch, 0xB18370C2u, [](auto& r, auto&) {
        r[0] = r[0] <= 1u ? 0u : 0x80350001u;
    }) && ok;
    ok = add(SceTouch, 0x41194411u, [](auto& r, auto&) {
        r[0] = r[0] <= 1u ? 0u : 0x80350001u;
    }) && ok;

    // Event flags. Wait/poll are non-blocking in this cooperative runtime;
    // unmet patterns return the busy status instead of a fabricated wake-up.
    const auto create_event_flag = [this](auto& r, auto&) {
        const auto uid = next_uid_++;
        event_flags_.emplace(uid, GuestEventFlag{r[2]});
        r[0] = uid;
    };
    const auto set_event_flag = [this](auto& r, auto&) {
        const auto it = event_flags_.find(r[0]);
        if (it == event_flags_.end()) { r[0] = ErrorInvalid; return; }
        it->second.pattern |= r[1]; r[0] = 0;
    };
    const auto clear_event_flag = [this](auto& r, auto&) {
        const auto it = event_flags_.find(r[0]);
        if (it == event_flags_.end()) { r[0] = ErrorInvalid; return; }
        it->second.pattern &= ~r[1]; r[0] = 0;
    };
    const auto wait_event_flag = [this](auto& r, auto& m) {
        const auto it = event_flags_.find(r[0]);
        if (it == event_flags_.end() || r[1] == 0) { r[0] = ErrorInvalid; return; }
        const auto mode = r[2];
        const bool and_mode = (mode & 1u) != 0;
        const auto matched = it->second.pattern & r[1];
        const bool ready = and_mode ? matched == r[1] : matched != 0;
        if (!ready) { r[0] = ErrorBusy; return; }
        if (r[3] != 0 && !m.Write32(r[3], matched)) { r[0] = ErrorInvalid; return; }
        if ((mode & 0x10u) != 0) it->second.pattern &= ~matched;
        if ((mode & 0x20u) != 0) it->second.pattern = 0;
        r[0] = 0;
    };
    ok = add(SceLibKernel, 0x8516D040u, create_event_flag) && ok;
    ok = add(SceLibKernel, 0x83C0E2AFu, wait_event_flag) && ok;
    ok = add(SceLibKernel, 0x1FBB0FE1u, wait_event_flag) && ok;
    ok = add(SceLibKernel, 0x2A12D9B7u, [this](auto& r, auto& m) {
        const auto it = event_flags_.find(r[0]);
        if (it == event_flags_.end()) { r[0] = ErrorInvalid; return; }
        it->second.pattern = r[1];
        if (r[2] != 0 && !m.Write32(r[2], 0)) { r[0] = ErrorInvalid; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0xEC94DFF7u, set_event_flag) && ok;
    ok = add(SceThreadmgr, 0x4CB87CA7u, clear_event_flag) && ok;
    ok = add(SceThreadmgr, 0x5840162Cu, [this](auto& r, auto&) {
        r[0] = event_flags_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;
    ok = add(SceThreadmgr, 0x9A68F547u, [this](auto& r, auto&) {
        r[0] = event_flags_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;

    // Counting semaphores. Wait is cooperative/non-blocking: an unavailable
    // count returns the Vita busy status rather than pretending the wait succeeded.
    const auto create_sema = [this](auto& r, auto&) {
        const auto initial = r[2];
        const auto maximum = r[3];
        if (maximum == 0 || initial > maximum || maximum > 0x100000u) {
            r[0] = ErrorInvalid; return;
        }
        const auto uid = next_uid_++;
        semaphores_.emplace(uid, GuestSemaphore{initial, maximum});
        r[0] = uid;
    };
    const auto wait_sema = [this](auto& r, auto&) {
        const auto it = semaphores_.find(r[0]);
        const auto requested = r[1];
        if (it == semaphores_.end() || requested == 0) { r[0] = ErrorInvalid; return; }
        if (it->second.count < requested) { r[0] = ErrorBusy; return; }
        it->second.count -= requested; r[0] = 0;
    };
    const auto signal_sema = [this](auto& r, auto&) {
        const auto it = semaphores_.find(r[0]);
        const auto signal = r[1];
        if (it == semaphores_.end() || signal == 0 ||
            static_cast<std::uint64_t>(it->second.count) + signal > it->second.maximum) {
            r[0] = ErrorInvalid; return;
        }
        it->second.count += signal; r[0] = 0;
    };
    ok = add(SceLibKernel, 0x1BD67366u, create_sema) && ok;
    ok = add(SceLibKernel, 0x297AA2AEu, create_sema) && ok;
    ok = add(SceLibKernel, 0x0C7B834Bu, wait_sema) && ok;
    ok = add(SceLibKernel, 0x174692B4u, wait_sema) && ok;
    ok = add(SceLibKernel, 0x66D6BF05u, [this](auto& r, auto& m) {
        const auto it = semaphores_.find(r[0]);
        if (it == semaphores_.end() || r[1] > it->second.maximum) { r[0] = ErrorInvalid; return; }
        it->second.count = r[1];
        if (r[2] != 0 && !m.Write32(r[2], 0)) { r[0] = ErrorInvalid; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0xDB32948Au, [this](auto& r, auto&) {
        r[0] = semaphores_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;
    ok = add(SceThreadmgr, 0x866EF048u, wait_sema) && ok;
    ok = add(SceThreadmgr, 0xE6B761D1u, signal_sema) && ok;

    ok = add(SceLibKernel, 0xB295EB61u, [this](auto& r, auto&) {
        const auto key = r[0];
        const auto base = current_tls_base_ != 0 ? current_tls_base_ : main_tls_base_;
        if (base == 0 || key >= 256u) { r[0] = ErrorInvalid; return; }
        r[0] = base + key * 4u;
    }) && ok;

    // User memory blocks: each allocation is page-aligned guest memory with a UID.
    ok = add(SceSysmem, 0xB9D5EBDEu, [this](auto& r, auto&) {
        r[0] = AllocateMemBlock(r[2]);
    }) && ok;
    ok = add(SceSysmem, 0xB8EF5818u, [this](auto& r, auto& m) {
        const auto it = mem_blocks_.find(r[0]);
        if (it == mem_blocks_.end() || !m.Write32(r[1], it->second.base)) {
            r[0] = ErrorInvalid; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceSysmem, 0xA91E15EEu, [this](auto& r, auto&) {
        const auto it = mem_blocks_.find(r[0]);
        if (it == mem_blocks_.end()) { r[0] = ErrorInvalid; return; }
        memory_.UnmapRegion(it->second.base); mem_blocks_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(SceSysmem, 0xA33B99D1u, [this](auto& r, auto&) {
        const auto address = r[0];
        for (const auto& [uid, block] : mem_blocks_) {
            if (address >= block.base &&
                static_cast<std::uint64_t>(address) + r[1] <=
                static_cast<std::uint64_t>(block.base) + block.size) {
                r[0] = uid; return;
            }
        }
        r[0] = ErrorInvalid;
    }) && ok;

    ok = add(SceLibKernel, 0xD11A5103u, [this](auto& r, auto& m) {
        constexpr std::uint32_t InfoSize = 0x1B8u;
        constexpr std::uint32_t SegmentOffset = 0x154u;
        constexpr std::uint32_t SegmentSize = 0x18u;
        const auto address = r[0], output = r[1];
        if (!m.IsMapped(output, InfoSize)) { r[0] = ErrorInvalid; return; }
        const VitaKernelModuleInfo* found = nullptr;
        for (const auto& module : modules_) {
            for (const auto& segment : module.segments) {
                const auto end = static_cast<std::uint64_t>(segment.guest_base) +
                                 segment.memory_size;
                if (address >= segment.guest_base && address < end) {
                    found = &module; break;
                }
            }
            if (found) break;
        }
        if (!found) { r[0] = 0x8002D013u; return; }
        for (std::uint32_t offset = 0; offset < InfoSize; offset += 4)
            m.Write32(output + offset, 0);
        m.Write32(output, InfoSize);
        m.Write32(output + 4, found->module_id);
        m.Write16(output + 8, 0);
        m.Write8(output + 10, 1); m.Write8(output + 11, 0);
        const auto write_text = [&m](std::uint32_t destination, std::uint32_t capacity,
                                      const std::string& value) {
            const auto count = std::min<std::size_t>(capacity - 1, value.size());
            for (std::size_t i = 0; i < count; ++i)
                m.Write8(destination + static_cast<std::uint32_t>(i),
                         static_cast<std::uint8_t>(value[i]));
            m.Write8(destination + static_cast<std::uint32_t>(count), 0);
        };
        write_text(output + 0x0C, 28u, found->module_name);
        m.Write32(output + 0x2C, found->start_entry);
        write_text(output + 0x54, 256u, found->guest_path);
        for (std::size_t i = 0; i < found->segments.size() && i < 4; ++i) {
            const auto& segment = found->segments[i];
            const auto base = output + SegmentOffset +
                              static_cast<std::uint32_t>(i) * SegmentSize;
            m.Write32(base, SegmentSize);
            m.Write32(base + 4, segment.flags & 7u);
            m.Write32(base + 8, segment.guest_base);
            m.Write32(base + 12, segment.memory_size);
            m.Write32(base + 16, segment.file_size);
            m.Write32(base + 20, 0);
        }
        m.Write32(output + 0x1B4, found->state);
        r[0] = 0;
    }) && ok;

    // POSIX-like file I/O mapped beneath the selected game asset root.
    ok = add(SceLibKernel, 0x29482F7Fu, [this](auto& r, auto& m) {
        std::string guest_path;
        if (!ReadCString(r[0], guest_path)) { r[0] = NegativeErrno(EFAULT); return; }
        if (!m.IsMapped(r[1], 0x58u)) { r[0] = NegativeErrno(EFAULT); return; }
        const auto path = ResolveGuestPath(guest_path);
        if (path.empty()) { r[0] = NegativeErrno(EACCES); return; }
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec) {
            r[0] = NegativeErrno(ENOENT); return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0xBCA5B623u, [this](auto& r, auto& m) {
        std::string guest_path;
        if (!ReadCString(r[0], guest_path)) { r[0] = NegativeErrno(EFAULT); return; }
        if (!m.IsMapped(r[1], 0x58u)) { r[0] = NegativeErrno(EFAULT); return; }
        const auto path = ResolveGuestPath(guest_path);
        if (path.empty()) { r[0] = NegativeErrno(EACCES); return; }
        std::error_code ec;
        const auto status = std::filesystem::status(path, ec);
        if (ec || !std::filesystem::exists(status)) {
            r[0] = NegativeErrno(ENOENT); return;
        }
        std::uint32_t mode = 000400u | 000200u | 000004u | 000002u;
        std::uint64_t size = 0;
        if (std::filesystem::is_directory(status)) {
            mode |= 0010000u;
        } else if (std::filesystem::is_regular_file(status)) {
            mode |= 0020000u;
            size = std::filesystem::file_size(path, ec);
            if (ec) { r[0] = NegativeErrno(EIO); return; }
        } else {
            r[0] = NegativeErrno(ENOENT); return;
        }
        const auto out = r[1];
        for (std::uint32_t offset = 0; offset < 0x58u; offset += 4)
            m.Write32(out + offset, 0);
        m.Write32(out, mode);
        m.Write32(out + 4, 0);
        m.Write32(out + 8, static_cast<std::uint32_t>(size));
        m.Write32(out + 12, static_cast<std::uint32_t>(size >> 32));
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x6C60AC61u, [this](auto& r, auto&) {
        std::string path;
        if (!ReadCString(r[0], path)) { r[0] = NegativeErrno(EFAULT); return; }
        r[0] = OpenFile(path, r[1]);
    }) && ok;
    ok = add(SceLibKernel, 0x99BA173Eu, [this](auto& r, auto&) {
        const auto it = files_.find(r[0]);
        if (it == files_.end()) { r[0] = NegativeErrno(EBADF); return; }
        const auto offset = static_cast<std::int64_t>(
            (static_cast<std::uint64_t>(r[2]) << 32) | r[1]);
        std::ios::seekdir direction = std::ios::beg;
        if (r[3] == 1) direction = std::ios::cur;
        else if (r[3] == 2) direction = std::ios::end;
        else if (r[3] != 0) { r[0] = NegativeErrno(EINVAL); return; }
        it->second.stream.clear();
        if (it->second.readable) it->second.stream.seekg(offset, direction);
        if (it->second.writable) it->second.stream.seekp(offset, direction);
        if (!it->second.stream) { r[0] = NegativeErrno(EIO); return; }
        const auto pos = it->second.readable
            ? it->second.stream.tellg() : it->second.stream.tellp();
        const auto value = static_cast<std::uint64_t>(pos);
        r[0] = static_cast<std::uint32_t>(value);
        r[1] = static_cast<std::uint32_t>(value >> 32);
    }) && ok;
    ok = add(SceIofilemgr, 0xFDB32293u, [this](auto& r, auto&) {
        r[0] = ReadFile(r[0], r[1], r[2]);
    }) && ok;
    ok = add(SceIofilemgr, 0x34EFD876u, [this](auto& r, auto&) {
        r[0] = WriteFile(r[0], r[1], r[2]);
    }) && ok;
    ok = add(SceIofilemgr, 0xC70B8886u, [this](auto& r, auto&) {
        const auto it = files_.find(r[0]);
        if (it == files_.end()) { r[0] = NegativeErrno(EBADF); return; }
        it->second.stream.close(); files_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(SceIofilemgr, 0x16512F59u, [this](auto& r, auto&) {
        const auto it = files_.find(r[0]);
        if (it == files_.end()) { r[0] = NegativeErrno(EBADF); return; }
        it->second.stream.flush(); r[0] = it->second.stream ? 0u : NegativeErrno(EIO);
    }) && ok;

    ok = add(SceLibKernel, 0x5EA3B6CEu, [this](auto& r, auto&) {
        const auto output = FormatGuestVaList(r[0], r[1]);
        std::cout << output;
        r[0] = static_cast<std::uint32_t>(output.size());
    }) && ok;

    // libc diagnostics and formatting. ARM EABI variadic arguments occupy r0-r3,
    // then 32-bit words at the caller's stack pointer.
    ok = add(SceLibKernel, 0xFA26BC62u, [this](auto& r, auto&) {
        const auto output = FormatGuest(r, r[0], 1, r[13]);
        std::cout << output;
        r[0] = static_cast<std::uint32_t>(output.size());
    }) && ok;
    ok = add(SceLibKernel, 0x8CBA03D5u, [this](auto& r, auto& m) {
        const auto output = FormatGuest(r, r[2], 3, r[13]);
        const auto capacity = r[1];
        if (capacity != 0) {
            if (!m.IsMapped(r[0], capacity)) { r[0] = ErrorInvalid; return; }
            const auto count = std::min<std::size_t>(output.size(), capacity - 1);
            for (std::size_t i = 0; i < count; ++i)
                m.Write8(r[0] + static_cast<std::uint32_t>(i),
                         static_cast<std::uint8_t>(output[i]));
            m.Write8(r[0] + static_cast<std::uint32_t>(count), 0);
        }
        r[0] = static_cast<std::uint32_t>(output.size());
    }) && ok;

    // Process libc compatibility helpers.
    ok = add(SceProcessmgr, 0x2BE3E066u, [this](auto& r, auto&) {
        r[0] = process_param_va_ != 0 ? process_param_va_ : ErrorInvalid;
    }) && ok;
    ok = add(SceProcessmgr, 0x0039BE45u, [this](auto& r, auto& m) {
        const auto now = static_cast<std::uint32_t>(std::chrono::system_clock::to_time_t(
            std::chrono::system_clock::now()));
        if (r[0] != 0 && !m.Write32(r[0], now)) { r[0] = ErrorInvalid; return; }
        r[0] = now;
    }) && ok;
    ok = add(SceProcessmgr, 0x9E45DA09u, [](auto& r, auto&) {
        r[0] = static_cast<std::uint32_t>(std::clock());
    }) && ok;
    ok = add(SceProcessmgr, 0x4B879059u, [](auto& r, auto& m) {
        const auto address = r[0];
        if (!m.IsMapped(address, 8)) { r[0] = ErrorInvalid; return; }
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
        m.Write32(address, static_cast<std::uint32_t>(us / 1000000));
        m.Write32(address + 4, static_cast<std::uint32_t>(us % 1000000));
        r[0] = 0;
    }) && ok;
    ok = add(SceProcessmgr, 0xEB6E50BBu, [](auto& r, auto&) { r[0] = ErrorInvalid; }) && ok;


    // Additional core imports discovered in the real MK9 import table.
    // These handlers model objects in guest memory and return real errors for
    // invalid handles/pointers; they do not manufacture successful wait events.
    const auto read_optional_name = [this](std::uint32_t address, std::string& name) {
        if (address == 0) { name.clear(); return true; }
        return ReadCString(address, name);
    };

    // Regular mutexes (separate from the address-backed lightweight mutex API).
    ok = add(SceLibKernel, 0xED53334Au, [this, read_optional_name](auto& r, auto&) {
        std::string name;
        if (!read_optional_name(r[0], name) || r[2] > 1u ||
            (r[3] != 0 && !memory_.IsMapped(r[3], 8u))) {
            r[0] = ErrorInvalid; return;
        }
        const auto uid = next_uid_++;
        GuestMutex mutex{};
        mutex.name = std::move(name);
        mutex.attributes = r[1];
        if (r[2] == 0u) { mutex.owner = current_thread_uid_; mutex.depth = 1u; }
        mutexes_.emplace(uid, std::move(mutex));
        r[0] = uid;
    }) && ok;
    const auto lock_mutex = [this](auto& r, auto&) {
        const auto it = mutexes_.find(r[0]);
        const auto depth = r[1];
        if (it == mutexes_.end() || depth == 0u || depth > 0x10000u) {
            r[0] = ErrorInvalid; return;
        }
        auto& mutex = it->second;
        if (mutex.owner == 0u) {
            mutex.owner = current_thread_uid_;
            mutex.depth = depth;
            r[0] = 0;
            return;
        }
        if (mutex.owner == current_thread_uid_ && (mutex.attributes & 0x200u) != 0u) {
            if (static_cast<std::uint64_t>(mutex.depth) + depth > 0x10000u) {
                r[0] = ErrorInvalid; return;
            }
            mutex.depth += depth;
            r[0] = 0;
            return;
        }
        // The host currently runs guest threads cooperatively. A contended
        // lock cannot safely block the host thread without a full guest scheduler.
        r[0] = ErrorBusy;
    };
    const auto unlock_mutex = [this](auto& r, auto&) {
        const auto it = mutexes_.find(r[0]);
        const auto depth = r[1];
        if (it == mutexes_.end() || depth == 0u ||
            it->second.owner != current_thread_uid_ || depth > it->second.depth) {
            r[0] = ErrorInvalid; return;
        }
        it->second.depth -= depth;
        if (it->second.depth == 0u) it->second.owner = 0u;
        r[0] = 0;
    };
    ok = add(SceLibKernel, 0x1D8D7945u, lock_mutex) && ok;
    ok = add(SceThreadmgr, 0x72FC1F54u, lock_mutex) && ok;
    ok = add(SceThreadmgr, 0x1A372EC8u, unlock_mutex) && ok;
    ok = add(SceThreadmgr, 0x03E23AF6u, [this](auto& r, auto&) {
        const auto it = mutexes_.find(r[0]);
        if (it == mutexes_.end()) { r[0] = ErrorInvalid; return; }
        if (it->second.open_count > 1u) --it->second.open_count;
        else if (it->second.owner == 0u) mutexes_.erase(it);
        else { r[0] = ErrorBusy; return; }
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0xCB78710Du, [this](auto& r, auto&) {
        const auto it = mutexes_.find(r[0]);
        if (it == mutexes_.end()) { r[0] = ErrorInvalid; return; }
        if (it->second.owner != 0u) { r[0] = ErrorBusy; return; }
        mutexes_.erase(it); r[0] = 0;
    }) && ok;

    // Conditions are tokenized for the current single-host-thread scheduler:
    // a signal can be consumed by a later wait; a wait without a signal reports busy.
    ok = add(SceLibKernel, 0x50572FDAu, [this, read_optional_name](auto& r, auto&) {
        std::string name;
        if (!read_optional_name(r[0], name) ||
            (r[2] != 0 && !mutexes_.contains(r[2])) ||
            (r[3] != 0 && !memory_.IsMapped(r[3], 4u))) {
            r[0] = ErrorInvalid; return;
        }
        const auto uid = next_uid_++;
        conditions_.emplace(uid, GuestCondition{std::move(name), r[2], 0u});
        r[0] = uid;
    }) && ok;
    ok = add(SceLibKernel, 0xC88D44ADu, [this](auto& r, auto& m) {
        const auto it = conditions_.find(r[0]);
        if (it == conditions_.end()) { r[0] = ErrorInvalid; return; }
        if (r[1] != 0 && !m.IsMapped(r[1], 4u)) { r[0] = ErrorInvalid; return; }
        if (it->second.pending_signals == 0u) { r[0] = ErrorBusy; return; }
        --it->second.pending_signals;
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x6ED2E2DCu, [this](auto& r, auto&) {
        const auto it = conditions_.find(r[0]);
        if (it == conditions_.end()) { r[0] = ErrorInvalid; return; }
        if (it->second.pending_signals < 0x10000u) ++it->second.pending_signals;
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x879E6EBDu, [this](auto& r, auto&) {
        r[0] = conditions_.erase(r[0]) ? 0u : ErrorInvalid;
    }) && ok;

    // Timers use the monotonic host clock and preserve elapsed microseconds
    // across start/stop cycles. The game receives a 64-bit SceKernelSysClock.
    ok = add(SceLibKernel, 0x2255B2A5u, [this, read_optional_name](auto& r, auto&) {
        std::string name;
        if (!read_optional_name(r[0], name) ||
            (r[2] != 0 && !memory_.IsMapped(r[2], 4u))) {
            r[0] = ErrorInvalid; return;
        }
        const auto uid = next_uid_++;
        GuestTimer timer{};
        timer.name = std::move(name);
        timer.attributes = r[1];
        timers_.emplace(uid, std::move(timer));
        r[0] = uid;
    }) && ok;
    ok = add(SceThreadmgr, 0xB6E286E7u, [this](auto& r, auto&) {
        std::string name;
        if (!ReadCString(r[0], name)) { r[0] = ErrorInvalid; return; }
        for (const auto& [uid, timer] : timers_)
            if (timer.name == name) { r[0] = uid; return; }
        r[0] = ErrorInvalid;
    }) && ok;
    ok = add(SceThreadmgr, 0x48091E0Cu, [this](auto& r, auto&) {
        const auto it = timers_.find(r[0]);
        if (it == timers_.end()) { r[0] = ErrorInvalid; return; }
        if (!it->second.started) {
            it->second.started_at = std::chrono::steady_clock::now();
            it->second.started = true;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0x381DC300u, [this](auto& r, auto& m) {
        const auto it = timers_.find(r[0]);
        if (it == timers_.end() || !m.IsMapped(r[1], 8u)) {
            r[0] = ErrorInvalid; return;
        }
        auto elapsed = it->second.accumulated_us;
        if (it->second.started)
            elapsed += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - it->second.started_at).count());
        m.Write32(r[1], static_cast<std::uint32_t>(elapsed));
        m.Write32(r[1] + 4u, static_cast<std::uint32_t>(elapsed >> 32));
        r[0] = 0;
    }) && ok;

    // Caller-owned arena allocator for SceClibMspace. Allocation metadata is
    // host-side; returned pointers always refer to the caller's mapped guest arena.
    ok = add(SceLibKernel, 0x3B9E301Au, [this](auto& r, auto& m) {
        const auto base = r[0], size = r[1];
        if (base == 0 || size < 32u || !m.IsMapped(base, size) ||
            mspaces_.contains(base)) { r[0] = 0; return; }
        mspaces_.emplace(base, GuestMspace{base, size, {}});
        r[0] = base;
    }) && ok;
    const auto mspace_allocate = [this](auto& r, auto&, bool aligned) {
        const auto it = mspaces_.find(r[0]);
        if (it == mspaces_.end()) { r[0] = 0; return; }
        const auto alignment = aligned ? r[1] : 8u;
        const auto requested = aligned ? r[2] : r[1];
        if (alignment < 4u || (alignment & (alignment - 1u)) != 0u ||
            requested > 0x4000000u) { r[0] = 0; return; }
        const auto need = std::max<std::uint64_t>(requested, 1u);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> used;
        used.reserve(it->second.allocations.size());
        for (const auto& item : it->second.allocations) used.push_back(item);
        std::sort(used.begin(), used.end());
        std::uint64_t candidate = it->second.base;
        const auto align_up = [alignment](std::uint64_t value) {
            return (value + alignment - 1u) & ~static_cast<std::uint64_t>(alignment - 1u);
        };
        candidate = align_up(candidate);
        for (const auto& item : used) {
            const auto used_begin = static_cast<std::uint64_t>(item.first);
            const auto used_end = used_begin + item.second;
            if (candidate + need <= used_begin) break;
            if (candidate < used_end) candidate = align_up(used_end);
        }
        const auto arena_end = static_cast<std::uint64_t>(it->second.base) + it->second.size;
        if (candidate + need > arena_end || candidate > 0xFFFFFFFFull) { r[0] = 0; return; }
        const auto address = static_cast<std::uint32_t>(candidate);
        it->second.allocations.emplace(address, static_cast<std::uint32_t>(need));
        r[0] = address;
    };
    ok = add(SceLibKernel, 0x86EF7680u, [mspace_allocate](auto& r, auto& m) mutable {
        mspace_allocate(r, m, false);
    }) && ok;
    ok = add(SceLibKernel, 0x3C847D57u, [mspace_allocate](auto& r, auto& m) mutable {
        mspace_allocate(r, m, true);
    }) && ok;
    ok = add(SceLibKernel, 0x9C56B4D1u, [this](auto& r, auto&) {
        const auto it = mspaces_.find(r[0]);
        if (it == mspaces_.end() || it->second.allocations.erase(r[1]) == 0u) {
            r[0] = ErrorInvalid; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0xAE1A21ECu, [this](auto& r, auto&) {
        r[0] = mspaces_.erase(r[0]) != 0u ? 0u : ErrorInvalid;
    }) && ok;

    // Directory enumeration and basic filesystem operations rooted below app0.
    ok = add(SceLibKernel, 0x9670D39Fu, [this](auto& r, auto&) {
        std::string guest_path;
        if (!ReadCString(r[0], guest_path)) { r[0] = NegativeErrno(EFAULT); return; }
        const auto path = ResolveGuestPath(guest_path);
        if (path.empty()) { r[0] = NegativeErrno(EACCES); return; }
        std::error_code ec;
        std::filesystem::create_directory(path, ec);
        if (ec) {
            r[0] = NegativeErrno(ec == std::errc::file_exists ? EEXIST : EIO);
            return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0xA9283DD0u, [this](auto& r, auto&) {
        std::string guest_path;
        if (!ReadCString(r[0], guest_path)) { r[0] = NegativeErrno(EFAULT); return; }
        const auto path = ResolveGuestPath(guest_path);
        if (path.empty()) { r[0] = NegativeErrno(EACCES); return; }
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec) || ec) {
            r[0] = NegativeErrno(ENOTDIR); return;
        }
        GuestDirectory directory{};
        for (std::filesystem::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
            directory.entries.push_back(it->path());
        if (ec) { r[0] = NegativeErrno(EIO); return; }
        const auto fd = next_fd_++;
        directories_.emplace(fd, std::move(directory));
        r[0] = fd;
    }) && ok;
    ok = add(SceLibKernel, 0x9C8B6624u, [this](auto& r, auto& m) {
        const auto it = directories_.find(r[0]);
        constexpr std::uint32_t DirentSize = 0x160u;
        constexpr std::uint32_t NameOffset = 0x58u;
        if (it == directories_.end() || !m.IsMapped(r[1], DirentSize)) {
            r[0] = NegativeErrno(EBADF); return;
        }
        if (it->second.cursor >= it->second.entries.size()) { r[0] = 0; return; }
        const auto& path = it->second.entries[it->second.cursor++];
        std::error_code ec;
        const auto status = std::filesystem::status(path, ec);
        if (ec) { r[0] = NegativeErrno(EIO); return; }
        for (std::uint32_t offset = 0; offset < DirentSize; offset += 4u)
            m.Write32(r[1] + offset, 0u);
        std::uint32_t mode = std::filesystem::is_directory(status) ? 0x1000u : 0x2000u;
        m.Write32(r[1], mode);
        if (std::filesystem::is_regular_file(status)) {
            const auto file_size = std::filesystem::file_size(path, ec);
            if (ec) { r[0] = NegativeErrno(EIO); return; }
            m.Write32(r[1] + 8u, static_cast<std::uint32_t>(file_size));
            m.Write32(r[1] + 12u, static_cast<std::uint32_t>(file_size >> 32));
        }
        const auto name = path.filename().string();
        const auto count = std::min<std::size_t>(name.size(), 255u);
        for (std::size_t i = 0; i < count; ++i)
            m.Write8(r[1] + NameOffset + static_cast<std::uint32_t>(i),
                     static_cast<std::uint8_t>(name[i]));
        m.Write8(r[1] + NameOffset + static_cast<std::uint32_t>(count), 0u);
        r[0] = 1;
    }) && ok;
    ok = add(SceIofilemgr, 0x422A221Au, [this](auto& r, auto&) {
        if (directories_.erase(r[0]) != 0u) { r[0] = 0; return; }
        const auto it = files_.find(r[0]);
        if (it == files_.end()) { r[0] = NegativeErrno(EBADF); return; }
        it->second.stream.close(); files_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(SceIofilemgr, 0x49252B9Bu, [this](auto& r, auto&) {
        const auto it = files_.find(r[0]);
        if (it == files_.end()) { r[0] = NegativeErrno(EBADF); return; }
        const auto offset = static_cast<std::int32_t>(r[1]);
        if (r[2] > 2u) { r[0] = NegativeErrno(EINVAL); return; }
        const auto direction = r[2] == 0u ? std::ios::beg :
                               r[2] == 1u ? std::ios::cur : std::ios::end;
        it->second.stream.clear();
        if (it->second.readable) it->second.stream.seekg(offset, direction);
        if (it->second.writable) it->second.stream.seekp(offset, direction);
        if (!it->second.stream) { r[0] = NegativeErrno(EIO); return; }
        const auto pos = it->second.readable ? it->second.stream.tellg() : it->second.stream.tellp();
        const auto value = static_cast<std::int64_t>(pos);
        if (value < 0 || value > 0x7FFFFFFFll) { r[0] = NegativeErrno(EOVERFLOW); return; }
        r[0] = static_cast<std::uint32_t>(value);
    }) && ok;

    // Thread status/termination helpers.
    ok = add(SceLibKernel, 0x8D9C5461u, [this](auto& r, auto& m) {
        constexpr std::uint32_t InfoSize = 0x80u;
        const auto it = threads_.find(r[0]);
        if (it == threads_.end() || !m.IsMapped(r[1], InfoSize) ||
            m.Read32(r[1]) < InfoSize) { r[0] = ErrorInvalid; return; }
        const auto out = r[1];
        for (std::uint32_t offset = 0; offset < InfoSize; offset += 4u)
            m.Write32(out + offset, 0u);
        m.Write32(out, InfoSize); m.Write32(out + 4u, 1u);
        const auto& thread = it->second;
        const auto name_count = std::min<std::size_t>(thread.name.size(), 31u);
        for (std::size_t i = 0; i < name_count; ++i)
            m.Write8(out + 8u + static_cast<std::uint32_t>(i),
                     static_cast<std::uint8_t>(thread.name[i]));
        m.Write32(out + 0x28u, thread.attributes);
        m.Write32(out + 0x2Cu, thread.completed ? 4u : (thread.started ? 2u : 1u));
        m.Write32(out + 0x30u, thread.entry);
        m.Write32(out + 0x34u, thread.stack_base + thread.stack_size);
        m.Write32(out + 0x38u, thread.stack_size);
        m.Write32(out + 0x3Cu, thread.priority);
        m.Write32(out + 0x40u, thread.priority);
        m.Write32(out + 0x44u, 0xF);
        m.Write32(out + 0x48u, 0xF);
        m.Write32(out + 0x5Cu, thread.exit_code);
        r[0] = 0;
    }) && ok;
    ok = add(SceLibKernel, 0xDDB395A9u, [this](auto& r, auto& m) {
        const auto it = threads_.find(r[0]);
        if (it == threads_.end()) { r[0] = ErrorInvalid; return; }
        if (!it->second.completed) { r[0] = ErrorBusy; return; }
        if (r[1] != 0 && !m.Write32(r[1], it->second.exit_code)) {
            r[0] = ErrorInvalid; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0x1D17DECFu, [this](auto& r, auto&) {
        if (!thread_exit_requester_) { r[0] = NegativeErrno(ENOSYS); return; }
        thread_exit_requester_();
        r[0] = 0;
    }) && ok;
    ok = add(SceThreadmgr, 0xCC18FBAEu, [](auto& r, auto&) {
        r[0] = 0;
    }) && ok;

    // The EABI divide-by-zero helpers have a defined safe fallback value.
    ok = add(SceLibKernel, 0x4373B548u, [](auto& r, auto&) { r[0] = 0; }) && ok;
    ok = add(SceLibKernel, 0xFB235848u, [](auto& r, auto&) { r[0] = 0; }) && ok;

    return ok;
}
} // namespace darkz::cpu
