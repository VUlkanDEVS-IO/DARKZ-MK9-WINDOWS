#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <unordered_map>

#include "cpu/guest_memory.hpp"

namespace darkz::cpu {

class ImportDispatcher final {
public:
    using Registers = std::array<std::uint32_t, 16>;
    using Handler = std::function<void(Registers&, GuestMemory&)>;

    bool Register(std::uint32_t import_id, Handler handler);
    std::optional<std::uint32_t> RegisterNid(std::uint32_t library_nid,
                                             std::uint32_t function_nid,
                                             Handler handler);
    bool RegisterGuestFunction(std::uint32_t import_id, std::uint32_t guest_address);
    std::optional<std::uint32_t> RegisterGuestFunctionNid(std::uint32_t library_nid,
                                                          std::uint32_t function_nid,
                                                          std::uint32_t guest_address);
    std::optional<std::uint32_t> ResolveNid(std::uint32_t library_nid,
                                           std::uint32_t function_nid) const;
    std::optional<std::uint32_t> RegisterUnresolvedNid(std::uint32_t library_nid,
                                                       std::uint32_t function_nid);
    std::optional<std::pair<std::uint32_t, std::uint32_t>> FindNidForId(
        std::uint32_t import_id) const;

    bool Dispatch(std::uint32_t import_id, Registers& registers, GuestMemory& memory,
                  std::uint32_t* cpsr = nullptr) const;
    bool HasHandler(std::uint32_t import_id) const noexcept;

private:
    static std::uint64_t MakeNidKey(std::uint32_t library_nid,
                                    std::uint32_t function_nid) noexcept;
    std::uint32_t AllocateDynamicId();

    std::unordered_map<std::uint32_t, Handler> handlers_;
    std::unordered_map<std::uint32_t, std::uint32_t> guest_targets_;
    std::unordered_map<std::uint64_t, std::uint32_t> nid_ids_;
    std::unordered_map<std::uint32_t, std::uint32_t> target_ids_;
    std::uint32_t next_dynamic_id_{0x00F00000u};
};

// Vita's normal import stub is a 12-byte ARM routine. Patch the 12-byte stub body; never overwrite 16-byte alignment padding.
bool PatchArmImportStub(GuestMemory& memory, std::uint32_t stub_va, std::uint32_t import_id);
bool PatchAuditedImports(GuestMemory& memory);

} // namespace darkz::cpu
