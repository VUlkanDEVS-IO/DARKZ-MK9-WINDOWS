#include "cpu/vita_kernel_hle.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <limits>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace darkz::cpu {
namespace {
constexpr std::uint32_t SceLibKernel = 0xCAE9ACE6u;
constexpr std::uint32_t SceThreadmgr = 0x859A24B1u;
constexpr std::uint32_t SceSysmem = 0x37FE725Au;
constexpr std::uint32_t SceProcessmgr = 0x2DD91812u;
constexpr std::uint32_t SceIofilemgr = 0xF2FF276Eu;
constexpr std::uint32_t SceAppUtil = 0x48E01D74u;
constexpr std::uint32_t SceCommonDialog = 0xE537816Cu;
constexpr std::uint32_t SceNet = 0x6BF8B2A2u;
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
}

VitaKernelRuntime::VitaKernelRuntime(GuestMemory& memory,
                                     std::filesystem::path asset_root)
    : memory_(memory), asset_root_(std::move(asset_root)) {
    std::error_code ec;
    if (asset_root_.empty()) asset_root_ = std::filesystem::current_path(ec);
    asset_root_ = std::filesystem::weakly_canonical(asset_root_, ec);
    if (ec) asset_root_ = std::filesystem::absolute(asset_root_).lexically_normal();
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
        current_tls_base_ = it->second.tls_base;
        const auto stack_pointer = it->second.stack_base + it->second.stack_size - 16u;
        const bool completed = thread_executor_(it->second.entry, stack_pointer, r[1], r[2], exit_code);
        current_tls_base_ = previous_tls;
        if (!completed) { r[0] = NegativeErrno(ENOSYS); return; }
        it->second.started = true;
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

    return ok;
}
} // namespace darkz::cpu
