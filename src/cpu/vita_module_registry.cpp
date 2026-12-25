#include "cpu/vita_module_registry.hpp"

namespace darkz::cpu {

std::uint64_t VitaModuleRegistry::Key(std::uint32_t library_nid,
                                      std::uint32_t symbol_nid) noexcept {
    return (static_cast<std::uint64_t>(library_nid) << 32) | symbol_nid;
}

bool VitaModuleRegistry::RegisterModule(const VitaLoadResult& module) {
    if (!module.loaded || module.module_name.empty()) return false;
    if (module_names_.contains(module.module_name)) return false;

    for (const auto& symbol : module.exported_functions) {
        if (symbol.library_nid == 0) continue; // per-module module_start/stop export namespace
        const auto key = Key(symbol.library_nid, symbol.function_nid);
        if (functions_.contains(key) && functions_.at(key) != symbol.guest_address)
            return false;
    }
    for (const auto& symbol : module.exported_variables) {
        if (symbol.library_nid == 0) continue;
        const auto key = Key(symbol.library_nid, symbol.variable_nid);
        if (variables_.contains(key) && variables_.at(key) != symbol.guest_address)
            return false;
    }

    for (const auto& symbol : module.exported_functions)
        if (symbol.library_nid != 0)
            functions_.emplace(Key(symbol.library_nid, symbol.function_nid), symbol.guest_address);
    for (const auto& symbol : module.exported_variables)
        if (symbol.library_nid != 0)
            variables_.emplace(Key(symbol.library_nid, symbol.variable_nid), symbol.guest_address);
    module_names_.emplace(module.module_name, true);
    return true;
}

std::optional<std::uint32_t> VitaModuleRegistry::FindFunction(
    std::uint32_t library_nid, std::uint32_t function_nid) const {
    const auto it = functions_.find(Key(library_nid, function_nid));
    return it == functions_.end() ? std::nullopt : std::optional<std::uint32_t>{it->second};
}

std::optional<std::uint32_t> VitaModuleRegistry::FindVariable(
    std::uint32_t library_nid, std::uint32_t variable_nid) const {
    const auto it = variables_.find(Key(library_nid, variable_nid));
    return it == variables_.end() ? std::nullopt : std::optional<std::uint32_t>{it->second};
}

VitaResolveStats VitaModuleRegistry::ResolveImports(
    VitaLoadResult& module, GuestMemory& memory, ImportDispatcher& dispatcher,
    ExternalVariableResolver external_variables) {
    VitaResolveStats stats{};
    module.unresolved_functions.clear();
    module.unresolved_variables.clear();

    for (auto& imported : module.imported_functions) {
        std::optional<std::uint32_t> dispatch_id;
        if (const auto target = FindFunction(imported.library_nid, imported.function_nid)) {
            dispatch_id = dispatcher.RegisterGuestFunctionNid(
                imported.library_nid, imported.function_nid, *target);
        } else {
            dispatch_id = dispatcher.ResolveNid(imported.library_nid, imported.function_nid);
        }

        if (!dispatch_id) {
            dispatch_id = dispatcher.RegisterUnresolvedNid(
                imported.library_nid, imported.function_nid);
            if (dispatch_id) PatchArmImportStub(memory, imported.stub_address, *dispatch_id);
            imported.dispatch_id = dispatch_id.value_or(0);
            module.unresolved_functions.emplace_back(imported.library_nid, imported.function_nid);
            ++stats.unresolved_functions;
            continue;
        }
        if (!PatchArmImportStub(memory, imported.stub_address, *dispatch_id)) {
            imported.dispatch_id = 0;
            module.unresolved_functions.emplace_back(imported.library_nid, imported.function_nid);
            ++stats.unresolved_functions;
            continue;
        }
        imported.dispatch_id = *dispatch_id;
        ++stats.functions_resolved;
    }

    for (auto& imported : module.imported_variables) {
        auto provider = FindVariable(imported.library_nid, imported.variable_nid);
        if (!provider && external_variables)
            provider = external_variables(imported.library_nid, imported.variable_nid);
        if (!provider || *provider == 0 || !memory.Write32(imported.slot_address, *provider)) {
            imported.provider_address = 0;
            module.unresolved_variables.emplace_back(imported.library_nid, imported.variable_nid);
            ++stats.unresolved_variables;
            continue;
        }
        imported.provider_address = *provider;
        ++stats.variables_resolved;
    }

    module.can_start = module.module_start_va != 0 &&
                       module.unresolved_functions.empty() &&
                       module.unresolved_variables.empty();
    if (module.can_start) module.error.clear();
    else if (module.module_start_va != 0)
        module.error = "Module loaded; unresolved imports remain after registry linking";
    return stats;
}

} // namespace darkz::cpu
