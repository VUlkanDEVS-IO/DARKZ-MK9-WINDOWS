#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>

#include "cpu/guest_memory.hpp"

namespace darkz::cpu {

class ImportDispatcher final {
public:
    using Registers = std::array<std::uint32_t, 16>;
    using Handler = std::function<void(Registers&, GuestMemory&)>;

    bool Register(std::uint32_t import_id, Handler handler);
    bool Dispatch(std::uint32_t import_id, Registers& registers, GuestMemory& memory) const;

private:
    std::unordered_map<std::uint32_t, Handler> handlers_;
};

// Import stubs are ARM-state 16-byte slots in the audited executable.
// Replace the placeholder body with SVC #import_id; BX LR.
bool PatchArmImportStub(GuestMemory& memory, std::uint32_t stub_va, std::uint32_t import_id);

// Patch all 563 audited MK9 function-import slots to SVC dispatch stubs.
bool PatchAuditedImports(GuestMemory& memory);

} // namespace darkz::cpu
