#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace darkz::cpu {
class GuestMemory;

struct VitaLoadedSegment {
    std::uint32_t program_header_index{};
    std::uint32_t guest_base{};
    std::uint32_t file_size{};
    std::uint32_t memory_size{};
    std::uint32_t flags{};
};

struct VitaExportedVariable {
    std::uint32_t library_nid{};
    std::uint32_t variable_nid{};
    std::uint32_t guest_address{};
};

struct VitaExportedFunction {
    std::uint32_t library_nid{};
    std::uint32_t function_nid{};
    std::uint32_t guest_address{};
};

struct VitaImportedFunction {
    std::uint32_t library_nid{};
    std::uint32_t function_nid{};
    std::uint32_t stub_address{};
    std::uint32_t dispatch_id{};
};

struct VitaImportedVariable {
    std::uint32_t library_nid{};
    std::uint32_t variable_nid{};
    std::uint32_t slot_address{};
    std::uint32_t provider_address{};
};

struct VitaLoadResult {
    bool loaded{};
    bool can_start{};
    std::string error;
    std::uint32_t image_base{};
    std::uint32_t module_info_va{};
    std::uint32_t module_start_va{};
    std::uint32_t process_param_va{};
    std::uint32_t sce_libc_param_va{};
    std::string module_name;
    std::vector<VitaExportedVariable> exported_variables;
    std::vector<VitaExportedFunction> exported_functions;
    std::vector<VitaImportedFunction> imported_functions;
    std::vector<VitaImportedVariable> imported_variables;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> unresolved_functions;
    std::uint32_t entry_field{};
    std::size_t relocation_count{};
    std::size_t patched_function_imports{};
    std::vector<VitaLoadedSegment> segments;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> unresolved_variables;
};

struct VitaLoadOptions {
    // ET_SCE_EXEC is fixed-address by default. A non-zero bias is useful for
    // controlled tests or a future ET_SCE_RELEXEC loader.
    std::int64_t load_bias{};
    bool patch_audited_function_imports{true};
    bool resolve_audited_variable_imports{true};
    std::function<std::optional<std::uint32_t>(std::uint32_t library_nid,
                                                std::uint32_t variable_nid)> resolve_variable;
    // Returns a registered ImportDispatcher ID. A zero/missing result leaves
    // the original Vita stub untouched and records the unresolved NID.
    std::function<std::optional<std::uint32_t>(std::uint32_t library_nid,
                                                std::uint32_t function_nid)> resolve_function;
};

class VitaElfLoader final {
public:
    // Loads ELF32 little-endian ARM ET_SCE_EXEC PT_LOAD segments, zeroes BSS,
    // applies supported Sony packed PT_SCE_RELA entries, parses export/import
    // tables, then resolves function stubs and variable pointer slots.
    static VitaLoadResult Load(std::span<const std::uint8_t> file,
                               GuestMemory& memory,
                               const VitaLoadOptions& options = {});
};
} // namespace darkz::cpu
