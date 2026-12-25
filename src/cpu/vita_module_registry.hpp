#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

#include "cpu/import_dispatcher.hpp"
#include "cpu/vita_elf_loader.hpp"

namespace darkz::cpu {

struct VitaResolveStats {
    std::size_t functions_resolved{};
    std::size_t variables_resolved{};
    std::size_t unresolved_functions{};
    std::size_t unresolved_variables{};
};

class VitaModuleRegistry final {
public:
    using ExternalVariableResolver =
        std::function<std::optional<std::uint32_t>(std::uint32_t, std::uint32_t)>;

    bool RegisterModule(const VitaLoadResult& module);
    VitaResolveStats ResolveImports(VitaLoadResult& module, GuestMemory& memory,
                                    ImportDispatcher& dispatcher,
                                    ExternalVariableResolver external_variables = {});
    std::optional<std::uint32_t> FindFunction(std::uint32_t library_nid,
                                              std::uint32_t function_nid) const;
    std::optional<std::uint32_t> FindVariable(std::uint32_t library_nid,
                                              std::uint32_t variable_nid) const;
    std::size_t ModuleCount() const noexcept { return module_names_.size(); }

private:
    static std::uint64_t Key(std::uint32_t library_nid, std::uint32_t symbol_nid) noexcept;

    std::unordered_map<std::uint64_t, std::uint32_t> functions_;
    std::unordered_map<std::uint64_t, std::uint32_t> variables_;
    std::unordered_map<std::string, bool> module_names_;
};

} // namespace darkz::cpu
