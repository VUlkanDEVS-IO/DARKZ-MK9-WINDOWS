#include "cpu/import_dispatcher.hpp"
#include "cpu/generated_imports.hpp"

#include <utility>

namespace darkz::cpu {

std::uint64_t ImportDispatcher::MakeNidKey(std::uint32_t library_nid,
                                          std::uint32_t function_nid) noexcept {
    return (static_cast<std::uint64_t>(library_nid) << 32) | function_nid;
}

std::uint32_t ImportDispatcher::AllocateDynamicId() {
    while (next_dynamic_id_ <= 0x00FFFFFFu &&
           (handlers_.contains(next_dynamic_id_) || guest_targets_.contains(next_dynamic_id_)))
        ++next_dynamic_id_;
    if (next_dynamic_id_ > 0x00FFFFFFu) return 0;
    return next_dynamic_id_++;
}

bool ImportDispatcher::Register(std::uint32_t import_id, Handler handler) {
    if (import_id == 0 || import_id > 0x00FFFFFF || !handler ||
        guest_targets_.contains(import_id))
        return false;
    return handlers_.emplace(import_id, std::move(handler)).second;
}

std::optional<std::uint32_t> ImportDispatcher::RegisterNid(
    std::uint32_t library_nid, std::uint32_t function_nid, Handler handler) {
    if (!handler) return std::nullopt;
    const auto key = MakeNidKey(library_nid, function_nid);
    if (const auto it = nid_ids_.find(key); it != nid_ids_.end()) {
        const auto id = it->second;
        if (handlers_.contains(id) || guest_targets_.contains(id)) return id;
        if (Register(id, std::move(handler))) return id;
        return std::nullopt;
    }

    std::uint32_t id = FindImportId(library_nid, function_nid);
    if (id == 0 || handlers_.contains(id) || guest_targets_.contains(id))
        id = AllocateDynamicId();
    if (id == 0 || !Register(id, std::move(handler))) return std::nullopt;
    nid_ids_.emplace(key, id);
    return id;
}

bool ImportDispatcher::RegisterGuestFunction(std::uint32_t import_id,
                                             std::uint32_t guest_address) {
    if (import_id == 0 || import_id > 0x00FFFFFFu || guest_address == 0 ||
        handlers_.contains(import_id))
        return false;
    return guest_targets_.emplace(import_id, guest_address).second;
}

std::optional<std::uint32_t> ImportDispatcher::RegisterGuestFunctionNid(
    std::uint32_t library_nid, std::uint32_t function_nid, std::uint32_t guest_address) {
    if (guest_address == 0) return std::nullopt;
    const auto key = MakeNidKey(library_nid, function_nid);
    if (const auto it = target_ids_.find(guest_address); it != target_ids_.end()) {
        nid_ids_[key] = it->second;
        return it->second;
    }
    if (const auto it = nid_ids_.find(key); it != nid_ids_.end() &&
        !handlers_.contains(it->second) && !guest_targets_.contains(it->second)) {
        if (!RegisterGuestFunction(it->second, guest_address)) return std::nullopt;
        target_ids_.emplace(guest_address, it->second);
        return it->second;
    }
    const auto id = AllocateDynamicId();
    if (id == 0 || !RegisterGuestFunction(id, guest_address)) return std::nullopt;
    target_ids_.emplace(guest_address, id);
    nid_ids_[key] = id;
    return id;
}

std::optional<std::uint32_t> ImportDispatcher::ResolveNid(
    std::uint32_t library_nid, std::uint32_t function_nid) const {
    const auto key = MakeNidKey(library_nid, function_nid);
    if (const auto it = nid_ids_.find(key); it != nid_ids_.end()) {
        if (handlers_.contains(it->second) || guest_targets_.contains(it->second))
            return it->second;
        return std::nullopt;
    }
    const auto audited = FindImportId(library_nid, function_nid);
    if (audited != 0 && (handlers_.contains(audited) || guest_targets_.contains(audited)))
        return audited;
    return std::nullopt;
}

std::optional<std::uint32_t> ImportDispatcher::RegisterUnresolvedNid(
    std::uint32_t library_nid, std::uint32_t function_nid) {
    const auto key = MakeNidKey(library_nid, function_nid);
    if (const auto it = nid_ids_.find(key); it != nid_ids_.end()) return it->second;
    auto id = FindImportId(library_nid, function_nid);
    if (id == 0 || handlers_.contains(id) || guest_targets_.contains(id))
        id = AllocateDynamicId();
    if (id == 0) return std::nullopt;
    nid_ids_.emplace(key, id);
    return id;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> ImportDispatcher::FindNidForId(
    std::uint32_t import_id) const {
    for (const auto& [key, id] : nid_ids_) {
        if (id == import_id)
            return std::pair{static_cast<std::uint32_t>(key >> 32),
                             static_cast<std::uint32_t>(key)};
    }
    if (const auto* symbol = FindImportById(import_id))
        return std::pair{symbol->library_nid, symbol->function_nid};
    return std::nullopt;
}

bool ImportDispatcher::HasHandler(std::uint32_t import_id) const noexcept {
    return handlers_.contains(import_id) || guest_targets_.contains(import_id);
}

bool ImportDispatcher::Dispatch(std::uint32_t import_id, Registers& registers,
                                 GuestMemory& memory, std::uint32_t* cpsr) const {
    if (const auto guest = guest_targets_.find(import_id); guest != guest_targets_.end()) {
        const auto target = guest->second;
        if (cpsr == nullptr && (target & 1u) != 0) return false;
        registers[15] = target & ~1u;
        if (cpsr != nullptr) {
            constexpr std::uint32_t ThumbBit = 1u << 5;
            *cpsr = (target & 1u) != 0 ? (*cpsr | ThumbBit) : (*cpsr & ~ThumbBit);
        }
        return true;
    }
    const auto it = handlers_.find(import_id);
    if (it == handlers_.end()) return false;
    it->second(registers, memory);
    return true;
}

bool PatchArmImportStub(GuestMemory& memory, std::uint32_t stub_va, std::uint32_t import_id) {
    if ((stub_va & 3u) != 0 || import_id == 0 || import_id > 0x00FFFFFF)
        return false;
    return memory.Write32(stub_va, 0xEF000000u | import_id) &&
           memory.Write32(stub_va + 4, 0xE12FFF1Eu) &&
           memory.Write32(stub_va + 8, 0xE1A00000u);
}

bool PatchAuditedImports(GuestMemory& memory) {
    for (const auto& symbol : kImportSymbols)
        if (!PatchArmImportStub(memory, symbol.stub_va, symbol.id)) return false;
    return true;
}

} // namespace darkz::cpu
