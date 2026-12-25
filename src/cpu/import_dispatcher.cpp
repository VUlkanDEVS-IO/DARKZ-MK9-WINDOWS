#include "cpu/import_dispatcher.hpp"
#include "cpu/generated_imports.hpp"

#include <utility>

namespace darkz::cpu {

bool ImportDispatcher::Register(std::uint32_t import_id, Handler handler) {
    if (import_id == 0 || import_id > 0x00FFFFFF || !handler)
        return false;
    return handlers_.emplace(import_id, std::move(handler)).second;
}

bool ImportDispatcher::Dispatch(std::uint32_t import_id, Registers& registers, GuestMemory& memory) const {
    const auto it = handlers_.find(import_id);
    if (it == handlers_.end())
        return false;
    it->second(registers, memory);
    return true;
}

bool PatchArmImportStub(GuestMemory& memory, std::uint32_t stub_va, std::uint32_t import_id) {
    if ((stub_va & 3u) != 0 || import_id == 0 || import_id > 0x00FFFFFF)
        return false;

    // ARM-state SVC #imm24, followed by BX LR and two harmless NOPs.
    return memory.Write32(stub_va, 0xEF000000u | import_id) &&
           memory.Write32(stub_va + 4, 0xE12FFF1Eu) &&
           memory.Write32(stub_va + 8, 0xE1A00000u) &&
           memory.Write32(stub_va + 12, 0xE1A00000u);
}


bool PatchAuditedImports(GuestMemory& memory) {
    for (const auto& symbol : kImportSymbols) {
        if (!PatchArmImportStub(memory, symbol.stub_va, symbol.id))
            return false;
    }
    return true;
}

} // namespace darkz::cpu
