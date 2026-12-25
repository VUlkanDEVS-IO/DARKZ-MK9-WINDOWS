#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include <unordered_set>

#include "cpu/import_dispatcher.hpp"

namespace darkz::cpu {

struct VitaKernelModuleSegment {
    std::uint32_t guest_base{};
    std::uint32_t memory_size{};
    std::uint32_t file_size{};
    std::uint32_t flags{};
};
struct VitaKernelModuleInfo {
    std::uint32_t module_id{};
    std::string module_name;
    std::string guest_path;
    std::uint32_t start_entry{};
    std::uint32_t state{2};
    std::vector<VitaKernelModuleSegment> segments;
};

class VitaKernelRuntime final {
public:
    explicit VitaKernelRuntime(GuestMemory& memory,
                               std::filesystem::path asset_root = {});
    ~VitaKernelRuntime();
    using ThreadExecutor = std::function<bool(std::uint32_t, std::uint32_t, std::uint32_t,
                                              std::uint32_t, std::uint32_t&)>;
    using ThreadExitRequester = std::function<void()>;
    bool Register(ImportDispatcher& dispatcher);
    void SetModules(std::vector<VitaKernelModuleInfo> modules);
    void SetThreadExecutor(ThreadExecutor executor) { thread_executor_ = std::move(executor); }
    void SetProcessParamAddress(std::uint32_t address) noexcept { process_param_va_ = address; }
    void SetThreadExitRequester(ThreadExitRequester requester) { thread_exit_requester_ = std::move(requester); }

private:
    struct MemBlock {
        std::uint32_t base{};
        std::uint32_t size{};
    };
    struct GuestThread {
        std::uint32_t entry{};
        std::uint32_t stack_base{};
        std::uint32_t stack_size{};
        bool started{};
        bool completed{};
        std::uint32_t exit_code{};
        std::uint32_t tls_uid{};
        std::uint32_t tls_base{};
        std::string name;
        std::uint32_t priority{128};
        std::uint32_t attributes{};
    };
    struct GuestSemaphore {
        std::uint32_t count{};
        std::uint32_t maximum{};
    };
    struct GuestEventFlag {
        std::uint32_t pattern{};
    };
    struct GuestMutex {
        std::string name;
        std::uint32_t attributes{};
        std::uint32_t owner{};
        std::uint32_t depth{};
        std::uint32_t open_count{1};
    };
    struct GuestCondition {
        std::string name;
        std::uint32_t mutex_id{};
        std::uint32_t pending_signals{};
    };
    struct GuestTimer {
        std::string name;
        std::uint32_t attributes{};
        bool started{};
        std::chrono::steady_clock::time_point started_at{};
        std::uint64_t accumulated_us{};
    };
    struct GuestMspace {
        std::uint32_t base{};
        std::uint32_t size{};
        std::unordered_map<std::uint32_t, std::uint32_t> allocations;
    };
    struct GuestDirectory {
        std::vector<std::filesystem::path> entries;
        std::size_t cursor{};
    };
    struct FileHandle {
        std::fstream stream;
        bool readable{};
        bool writable{};
    };
    struct NetEpollWatch {
        std::uint32_t events{};
        std::uint64_t data{};
    };

    static constexpr std::uint32_t ErrorInvalid = 0x80010016u;
    static constexpr std::uint32_t ErrorBusy = 0x8001000Au;
    static constexpr std::uint32_t ErrorNoMemory = 0x8001000Cu;

    bool ReadCString(std::uint32_t address, std::string& value) const;
    std::string FormatGuest(const ImportDispatcher::Registers& registers,
                            std::uint32_t format_address, std::uint32_t first_argument_register,
                            std::uint32_t stack_pointer) const;
    std::string FormatGuestVaList(std::uint32_t format_address,
                                  std::uint32_t va_list_address) const;
    std::filesystem::path ResolveGuestPath(const std::string& guest_path) const;
    std::uint32_t AllocateMemBlock(std::uint32_t size);
    std::uint32_t OpenFile(const std::string& path, std::uint32_t flags);
    std::uint32_t ReadFile(std::uint32_t fd, std::uint32_t destination, std::uint32_t size);
    std::uint32_t WriteFile(std::uint32_t fd, std::uint32_t source, std::uint32_t size);
    std::uint64_t ElapsedMicroseconds() const;

    GuestMemory& memory_;
    std::filesystem::path asset_root_;
    std::vector<VitaKernelModuleInfo> modules_;
    std::chrono::steady_clock::time_point epoch_{std::chrono::steady_clock::now()};
    std::unordered_map<std::uint32_t, MemBlock> mem_blocks_;
    std::unordered_map<std::uint32_t, GuestThread> threads_;
    std::unordered_map<std::uint32_t, FileHandle> files_;
    std::unordered_map<std::uint32_t, std::uintptr_t> net_sockets_;
    std::unordered_map<std::uint32_t, std::unordered_map<std::uint32_t, NetEpollWatch>> net_epolls_;
    std::unordered_set<std::uint32_t> net_resolvers_;
    std::unordered_set<std::uint32_t> net_dumps_;
    std::unordered_map<std::uint32_t, GuestDirectory> directories_;
    std::unordered_map<std::uint32_t, GuestMutex> mutexes_;
    std::unordered_map<std::uint32_t, GuestCondition> conditions_;
    std::unordered_map<std::uint32_t, GuestTimer> timers_;
    std::unordered_map<std::uint32_t, GuestMspace> mspaces_;
    std::unordered_map<std::uint32_t, bool> lw_mutexes_;
    std::unordered_map<std::uint32_t, bool> lw_conditions_;
    std::unordered_map<std::uint32_t, GuestSemaphore> semaphores_;
    std::unordered_map<std::uint32_t, GuestEventFlag> event_flags_;
    std::unordered_set<std::uint32_t> sysmodules_loaded_{0x0001u, 0x0007u, 0x0010u};
    std::array<std::uint32_t, 2> touch_sampling_state_{1u, 1u};
    std::uint32_t next_uid_{0x100u};
    std::uint32_t next_guest_base_{0x60000000u};
    std::uint32_t next_fd_{3u};
    std::uint32_t current_thread_uid_{1u};
    bool process_exit_requested_{};
    bool motion_sampling_{};
    std::uint32_t process_param_va_{};
    std::uint32_t controller_sampling_mode_{1u};
    std::uint32_t net_errno_va_{};
    std::uint32_t next_net_fd_{0x5000u};
    bool winsock_started_{};
    std::uint32_t main_tls_uid_{};
    std::uint32_t main_tls_base_{};
    std::uint32_t current_tls_base_{};
    ThreadExecutor thread_executor_;
    ThreadExitRequester thread_exit_requester_;
};

} // namespace darkz::cpu
