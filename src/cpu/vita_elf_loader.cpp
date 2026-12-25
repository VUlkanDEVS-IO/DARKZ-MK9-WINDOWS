#include "cpu/vita_elf_loader.hpp"

#include "cpu/generated_imports.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace darkz::cpu {
namespace {
constexpr std::uint32_t PT_LOAD = 1;
constexpr std::uint32_t PT_SCE_RELA = 0x60000000u;
constexpr std::uint16_t ET_SCE_EXEC = 0xFE00u;
constexpr std::uint16_t ET_SCE_RELEXEC = 0xFE04u;
constexpr std::uint16_t EM_ARM = 40;
constexpr std::uint32_t R_ARM_NONE = 0;
constexpr std::uint32_t R_ARM_ABS32 = 2;
constexpr std::uint32_t R_ARM_REL32 = 3;
constexpr std::uint32_t R_ARM_V4BX = 40;
constexpr std::uint32_t R_ARM_TARGET1 = 38;
constexpr std::uint32_t R_ARM_TARGET2 = 41;
constexpr std::uint32_t R_ARM_PREL31 = 42;
constexpr std::uint32_t R_ARM_MOVW_ABS_NC = 43;
constexpr std::uint32_t R_ARM_MOVT_ABS = 44;
constexpr std::uint32_t R_ARM_THM_MOVW_ABS_NC = 47;
constexpr std::uint32_t R_ARM_THM_MOVT_ABS = 48;

struct ProgramHeader {
    std::uint32_t type{}, offset{}, vaddr{}, paddr{}, filesz{}, memsz{}, flags{}, align{};
};

std::uint16_t U16(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint16_t>(b[o]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[o + 1]) << 8);
}
std::uint32_t U32(std::span<const std::uint8_t> b, std::size_t o) {
    return static_cast<std::uint32_t>(b[o]) |
           (static_cast<std::uint32_t>(b[o + 1]) << 8) |
           (static_cast<std::uint32_t>(b[o + 2]) << 16) |
           (static_cast<std::uint32_t>(b[o + 3]) << 24);
}
bool Range(std::size_t offset, std::size_t size, std::size_t total) {
    return offset <= total && size <= total - offset;
}
bool AddBias(std::uint32_t value, std::int64_t bias, std::uint32_t& result) {
    const auto sum = static_cast<std::int64_t>(value) + bias;
    if (sum < 0 || sum > std::numeric_limits<std::uint32_t>::max()) return false;
    result = static_cast<std::uint32_t>(sum);
    return true;
}
bool ResolveSegmentOffset(std::uint32_t encoded,
                          const std::vector<ProgramHeader>& phdrs,
                          const std::vector<std::uint32_t>& mapped_bases,
                          std::uint32_t& result) {
    const auto index = (encoded >> 30) & 0x3u;
    const auto offset = encoded & 0x3FFFFFFFu;
    if (index >= phdrs.size() || phdrs[index].type != PT_LOAD ||
        offset >= phdrs[index].memsz)
        return false;
    const auto address = static_cast<std::uint64_t>(mapped_bases[index]) + offset;
    if (address > UINT32_MAX) return false;
    result = static_cast<std::uint32_t>(address);
    return true;
}

bool RelocateOne(std::uint32_t code, std::uint32_t place,
                 std::uint32_t symbol_base, std::uint32_t addend,
                 GuestMemory& memory, std::string& error) {
    const auto target64 = static_cast<std::uint64_t>(symbol_base) + addend;
    if (target64 > UINT32_MAX) {
        error = "SCE relocation symbol plus addend overflows 32-bit guest address";
        return false;
    }
    const auto target = static_cast<std::uint32_t>(target64);
    switch (code) {
    case R_ARM_NONE:
    case R_ARM_V4BX:
        return true;
    case R_ARM_ABS32:
    case R_ARM_TARGET1:
        if (!memory.Write32(place, target)) { error = "ABS32 relocation target is unmapped"; return false; }
        return true;
    case R_ARM_REL32:
    case R_ARM_TARGET2:
        if (!memory.Write32(place, target - place)) { error = "REL32 relocation target is unmapped"; return false; }
        return true;
    case R_ARM_PREL31: {
        const auto original = memory.Read32(place);
        const auto value = (original & 0x80000000u) | ((target - place) & 0x7FFFFFFFu);
        if (!memory.Write32(place, value)) { error = "PREL31 relocation target is unmapped"; return false; }
        return true;
    }
    case R_ARM_MOVW_ABS_NC:
    case R_ARM_MOVT_ABS: {
        const auto instruction = memory.Read32(place);
        const auto immediate = static_cast<std::uint16_t>(
            code == R_ARM_MOVW_ABS_NC ? target & 0xFFFFu : target >> 16);
        const auto patched = (instruction & ~0x000F0FFFu) |
                             ((static_cast<std::uint32_t>(immediate & 0xF000u)) << 4) |
                             (immediate & 0x0FFFu);
        if (!memory.Write32(place, patched)) { error = "ARM MOVW/MOVT relocation target is unmapped"; return false; }
        return true;
    }
    case R_ARM_THM_MOVW_ABS_NC:
    case R_ARM_THM_MOVT_ABS: {
        const auto first = memory.Read16(place);
        const auto second = memory.Read16(place + 2);
        const auto immediate = static_cast<std::uint16_t>(
            code == R_ARM_THM_MOVW_ABS_NC ? target & 0xFFFFu : target >> 16);
        const auto patched_first = static_cast<std::uint16_t>(
            (first & ~0x040Fu) | ((immediate >> 12) & 0x000Fu) | ((immediate & 0x0800u) >> 1));
        const auto patched_second = static_cast<std::uint16_t>(
            (second & ~0x70FFu) | ((immediate & 0x0700u) << 4) | (immediate & 0x00FFu));
        if (!memory.Write16(place, patched_first) || !memory.Write16(place + 2, patched_second)) {
            error = "Thumb MOVW/MOVT relocation target is unmapped";
            return false;
        }
        return true;
    }
    default:
        error = "Unsupported Vita SCE relocation code " + std::to_string(code);
        return false;
    }
}

bool ApplySceRelocations(std::span<const std::uint8_t> file,
                         const std::vector<ProgramHeader>& phdrs,
                         const std::vector<std::uint32_t>& mapped_bases,
                         GuestMemory& memory, std::size_t& applied,
                         std::string& error) {
    for (const auto& ph : phdrs) {
        if (ph.type != PT_SCE_RELA) continue;
        if (!Range(ph.offset, ph.filesz, file.size())) {
            error = "PT_SCE_RELA exceeds file bounds";
            return false;
        }
        std::size_t cursor = ph.offset;
        const std::size_t end = cursor + ph.filesz;
        while (cursor < end) {
            if (!Range(cursor, 4, end)) { error = "Truncated SCE relocation header"; return false; }
            const std::uint32_t first = U32(file, cursor);
            const std::uint32_t format = first & 0xFu;
            std::uint32_t symseg{}, code{}, datseg{}, addend{}, offset{};
            std::size_t entry_size{};
            if (format == 0) {
                if (!Range(cursor, 12, end)) { error = "Truncated long SCE relocation"; return false; }
                symseg = (first >> 4) & 0xFu;
                code = (first >> 8) & 0xFFu;
                datseg = (first >> 16) & 0xFu;
                const auto code2 = (first >> 20) & 0xFFu;
                const auto dist2 = (first >> 28) & 0xFu;
                if (code2 != 0 || dist2 != 0) {
                    error = "Long SCE relocation contains a secondary relocation; unsupported";
                    return false;
                }
                addend = U32(file, cursor + 4);
                offset = U32(file, cursor + 8);
                entry_size = 12;
            } else if (format == 1) {
                if (!Range(cursor, 8, end)) { error = "Truncated short SCE relocation"; return false; }
                symseg = (first >> 4) & 0xFu;
                code = (first >> 8) & 0xFFu;
                datseg = (first >> 16) & 0xFu;
                const auto packed = U32(file, cursor + 4);
                offset = ((first >> 20) & 0xFFFu) | ((packed & 0xFFFFFu) << 12);
                addend = packed >> 20;
                entry_size = 8;
            } else {
                error = "Unknown SCE relocation entry format " + std::to_string(format);
                return false;
            }

            if (datseg >= phdrs.size() || phdrs[datseg].type != PT_LOAD ||
                (symseg != 0xFu && (symseg >= phdrs.size() || phdrs[symseg].type != PT_LOAD))) {
                error = "SCE relocation references a non-loadable program segment";
                return false;
            }
            if (offset > phdrs[datseg].memsz || phdrs[datseg].memsz - offset < 4) {
                error = "SCE relocation offset is outside its data segment";
                return false;
            }
            const auto place64 = static_cast<std::uint64_t>(mapped_bases[datseg]) + offset;
            const auto symbol_base = symseg == 0xFu ? 0u : mapped_bases[symseg];
            if (place64 > UINT32_MAX ||
                !RelocateOne(code, static_cast<std::uint32_t>(place64),
                             symbol_base, addend, memory, error))
                return false;
            ++applied;
            cursor += entry_size;
        }
    }
    return true;
}

bool ParseExports(GuestMemory& memory,
                  const std::vector<ProgramHeader>& phdrs,
                  const std::vector<std::uint32_t>& mapped_bases,
                  std::uint32_t module_info,
                  VitaLoadResult& result) {
    const auto top_encoded = memory.Read32(module_info + 36);
    const auto end_encoded = memory.Read32(module_info + 40);
    if (top_encoded == 0 && end_encoded == 0) return true;
    std::uint32_t cursor{}, end{};
    if (!ResolveSegmentOffset(top_encoded, phdrs, mapped_bases, cursor) ||
        !ResolveSegmentOffset(end_encoded, phdrs, mapped_bases, end) || end < cursor)
        return false;
    const auto table_bytes = static_cast<std::uint64_t>(end) - cursor;
    if (table_bytes > 0x100000u || !memory.IsMapped(cursor, static_cast<std::size_t>(table_bytes)))
        return false;
    while (cursor < end) {
        if (!memory.IsMapped(cursor, 0x20)) return false;
        const auto size = memory.Read16(cursor);
        if (size < 0x20 || size > end - cursor) return false;
        const auto function_count = memory.Read16(cursor + 6);
        const auto variable_count = memory.Read16(cursor + 8);
        const auto library_nid = memory.Read32(cursor + 16);
        const auto nid_table = memory.Read32(cursor + 24);
        const auto entry_table = memory.Read32(cursor + 28);
        const auto total = static_cast<std::uint64_t>(function_count) + variable_count;
        if (total > 65535u || !memory.IsMapped(nid_table, static_cast<std::size_t>(total * 4)) ||
            !memory.IsMapped(entry_table, static_cast<std::size_t>(total * 4))) return false;
        for (std::uint32_t i = 0; i < function_count; ++i) {
            const auto nid = memory.Read32(nid_table + i * 4);
            const auto address = memory.Read32(entry_table + i * 4);
            if (address == 0 || !memory.IsMapped(address & ~1u, 2)) return false;
            result.exported_functions.push_back({library_nid, nid, address});
        }
        for (std::uint32_t i = 0; i < variable_count; ++i) {
            const auto index = static_cast<std::uint32_t>(function_count) + i;
            const auto nid = memory.Read32(nid_table + index * 4);
            const auto address = memory.Read32(entry_table + index * 4);
            if (address == 0 || !memory.IsMapped(address, 1)) return false;
            result.exported_variables.push_back({library_nid, nid, address});
        }
        cursor += size;
    }
    return cursor == end;
}

void ParseProcessParam(std::span<const std::uint8_t> file,
                       const std::vector<ProgramHeader>& phdrs,
                       const std::vector<std::uint32_t>& mapped_bases,
                       GuestMemory& memory, VitaLoadResult& result) {
    constexpr std::uint32_t Magic = 0x32505350u; // PSP2
    for (std::size_t magic_offset = 4; magic_offset + 0x30 <= file.size(); ++magic_offset) {
        if (U32(file, magic_offset) != Magic) continue;
        const auto start = magic_offset - 4;
        const auto size = U32(file, start);
        const auto version = U32(file, start + 8);
        if ((size != 0x30 && size != 0x34) ||
            (version != 5 && version != 6) || size > file.size() - start)
            continue;
        for (std::size_t i = 0; i < phdrs.size(); ++i) {
            const auto& ph = phdrs[i];
            if (ph.type != PT_LOAD || start < ph.offset ||
                start + size > static_cast<std::uint64_t>(ph.offset) + ph.filesz)
                continue;
            const auto address64 = static_cast<std::uint64_t>(mapped_bases[i]) + start - ph.offset;
            if (address64 > UINT32_MAX) continue;
            const auto address = static_cast<std::uint32_t>(address64);
            if (!memory.IsMapped(address, size) || memory.Read32(address + 4) != Magic)
                continue;
            const auto libc_param = memory.Read32(address + 0x2C);
            if (libc_param == 0 || !memory.IsMapped(libc_param, 4)) continue;
            result.process_param_va = address;
            result.sce_libc_param_va = libc_param;
            return;
        }
    }
}

bool ParseImports(GuestMemory& memory,
                  const std::vector<ProgramHeader>& phdrs,
                  const std::vector<std::uint32_t>& mapped_bases,
                  std::uint32_t module_info,
                  const VitaLoadOptions& options,
                  VitaLoadResult& result) {
    const auto top_encoded = memory.Read32(module_info + 44);
    const auto end_encoded = memory.Read32(module_info + 48);
    if (top_encoded == 0 && end_encoded == 0) return true;
    std::uint32_t cursor{}, end{};
    if (!ResolveSegmentOffset(top_encoded, phdrs, mapped_bases, cursor) ||
        !ResolveSegmentOffset(end_encoded, phdrs, mapped_bases, end) || end < cursor)
        return false;
    const auto table_bytes = static_cast<std::uint64_t>(end) - cursor;
    if (table_bytes > 0x100000u || !memory.IsMapped(cursor, static_cast<std::size_t>(table_bytes)))
        return false;
    while (cursor < end) {
        if (!memory.IsMapped(cursor, 4)) return false;
        const auto size = memory.Read16(cursor);
        if (size != 0x34 || size > end - cursor || !memory.IsMapped(cursor, size))
            return false; // 0x24 newer format is intentionally not guessed.
        const auto version = memory.Read16(cursor + 2);
        const auto function_count = memory.Read16(cursor + 6);
        const auto variable_count = memory.Read16(cursor + 8);
        const auto unknown_count = memory.Read16(cursor + 10);
        const auto library_nid = memory.Read32(cursor + 16);
        const auto function_nids = memory.Read32(cursor + 28);
        const auto function_entries = memory.Read32(cursor + 32);
        const auto variable_nids = memory.Read32(cursor + 36);
        const auto variable_entries = memory.Read32(cursor + 40);
        const auto unknown_nids = memory.Read32(cursor + 44);
        const auto unknown_entries = memory.Read32(cursor + 48);
        if (version == 0 || version > 5 || unknown_count != 0) return false;
        if (function_count && (!memory.IsMapped(function_nids, function_count * 4u) ||
                               !memory.IsMapped(function_entries, function_count * 4u))) return false;
        if (variable_count && (!memory.IsMapped(variable_nids, variable_count * 4u) ||
                               !memory.IsMapped(variable_entries, variable_count * 4u))) return false;
        if (unknown_count && (!memory.IsMapped(unknown_nids, unknown_count * 4u) ||
                              !memory.IsMapped(unknown_entries, unknown_count * 4u))) return false;
        for (std::uint32_t i = 0; i < function_count; ++i) {
            const auto nid = memory.Read32(function_nids + i * 4);
            const auto stub = memory.Read32(function_entries + i * 4);
            const auto dispatch_id = options.resolve_function
                ? options.resolve_function(library_nid, nid)
                : std::optional<std::uint32_t>{FindImportId(library_nid, nid)};
            std::uint32_t resolved_id = dispatch_id.value_or(0);
            if (resolved_id != 0 && options.patch_audited_function_imports) {
                if (!PatchArmImportStub(memory, stub, resolved_id)) return false;
                ++result.patched_function_imports;
            } else {
                // A known dispatcher ID is not a resolved import until the
                // guest stub has actually been patched to invoke it.
                result.unresolved_functions.emplace_back(library_nid, nid);
            }
            result.imported_functions.push_back({library_nid, nid, stub, resolved_id});
        }
        for (std::uint32_t i = 0; i < variable_count; ++i) {
            const auto nid = memory.Read32(variable_nids + i * 4);
            const auto slot = memory.Read32(variable_entries + i * 4);
            const auto address = options.resolve_audited_variable_imports && options.resolve_variable
                ? options.resolve_variable(library_nid, nid)
                : std::optional<std::uint32_t>{};
            const auto provider = address.value_or(0);
            if (provider != 0 && !memory.Write32(slot, provider)) return false;
            if (provider == 0) result.unresolved_variables.emplace_back(library_nid, nid);
            result.imported_variables.push_back({library_nid, nid, slot, provider});
        }
        cursor += size;
    }
    return cursor == end;
}
} // namespace

VitaLoadResult VitaElfLoader::Load(std::span<const std::uint8_t> file,
                                   GuestMemory& memory,
                                   const VitaLoadOptions& options) {
    VitaLoadResult result{};
    auto fail = [&result](std::string message) -> VitaLoadResult {
        result.error = std::move(message);
        return result;
    };
    if (file.size() < 52 || file[0] != 0x7F || file[1] != 'E' ||
        file[2] != 'L' || file[3] != 'F')
        return fail("Input is not an ELF image");
    if (file[4] != 1 || file[5] != 1)
        return fail("Expected ELF32 little-endian image");
    const auto type = U16(file, 16);
    if (type != ET_SCE_EXEC && type != ET_SCE_RELEXEC)
        return fail("Expected ET_SCE_EXEC or ET_SCE_RELEXEC");
    if (U16(file, 18) != EM_ARM)
        return fail("ELF machine is not ARM");
    const auto entry = U32(file, 24);
    const auto phoff = U32(file, 28);
    const auto ehsize = U16(file, 40);
    const auto phentsize = U16(file, 42);
    const auto phnum = U16(file, 44);
    if (ehsize < 52 || phentsize < 32 || phnum == 0 || phnum > 64 ||
        !Range(phoff, static_cast<std::size_t>(phentsize) * phnum, file.size()))
        return fail("Invalid or out-of-range ELF program header table");

    std::vector<ProgramHeader> phdrs;
    phdrs.reserve(phnum);
    for (std::uint32_t i = 0; i < phnum; ++i) {
        const auto off = static_cast<std::size_t>(phoff) + static_cast<std::size_t>(i) * phentsize;
        phdrs.push_back({U32(file, off), U32(file, off + 4), U32(file, off + 8),
                         U32(file, off + 12), U32(file, off + 16), U32(file, off + 20),
                         U32(file, off + 24), U32(file, off + 28)});
    }

    std::uint32_t image_base = UINT32_MAX;
    std::vector<std::uint32_t> mapped_bases(phdrs.size(), 0);
    for (std::size_t i = 0; i < phdrs.size(); ++i) {
        const auto& ph = phdrs[i];
        if (ph.type != PT_LOAD) continue;
        if (ph.filesz > ph.memsz || !Range(ph.offset, ph.filesz, file.size()))
            return fail("Invalid PT_LOAD file/memory size or file range");
        std::uint32_t mapped{};
        if (!AddBias(ph.vaddr, options.load_bias, mapped))
            return fail("PT_LOAD address overflow after signed load bias");
        if (mapped < image_base) image_base = mapped;
        mapped_bases[i] = mapped;
    }
    if (image_base == UINT32_MAX)
        return fail("ELF has no PT_LOAD segments");

    std::vector<std::uint32_t> mapped_regions;
    for (std::size_t i = 0; i < phdrs.size(); ++i) {
        const auto& ph = phdrs[i];
        if (ph.type != PT_LOAD) continue;
        const auto initial = file.subspan(ph.offset, ph.filesz);
        if (!memory.MapRegion(mapped_bases[i], ph.memsz, initial)) {
            for (const auto base : mapped_regions) memory.UnmapRegion(base);
            return fail("Could not map PT_LOAD segment (overlap, alignment, or address-range error)");
        }
        mapped_regions.push_back(mapped_bases[i]);
        result.segments.push_back({static_cast<std::uint32_t>(i), mapped_bases[i],
                                   ph.filesz, ph.memsz, ph.flags});
    }

    if (!ApplySceRelocations(file, phdrs, mapped_bases, memory,
                             result.relocation_count, result.error)) {
        for (const auto base : mapped_regions) memory.UnmapRegion(base);
        result.segments.clear();
        return result;
    }

    result.image_base = image_base;
    result.entry_field = entry;
    std::uint32_t module_info{};
    if (!ResolveSegmentOffset(entry, phdrs, mapped_bases, module_info) ||
        !memory.IsMapped(module_info, 0x5C) ||
        memory.Read16(module_info + 2) != 0x0101u ||
        memory.Read8(module_info + 31) > 6u || memory.Read8(module_info + 4) == 0) {
        for (const auto base : mapped_regions) memory.UnmapRegion(base);
        result.segments.clear();
        return fail("SCE module-info location or metadata is invalid");
    }
    result.module_info_va = module_info;
    ParseProcessParam(file, phdrs, mapped_bases, memory, result);
    for (std::uint32_t i = 0; i < 27; ++i) {
        const auto ch = memory.Read8(module_info + 4 + i);
        if (ch == 0) break;
        result.module_name.push_back(static_cast<char>(ch));
    }

    const auto module_start_encoded = memory.Read32(module_info + 68);
    if (module_start_encoded != 0 &&
        !ResolveSegmentOffset(module_start_encoded, phdrs, mapped_bases, result.module_start_va)) {
        for (const auto base : mapped_regions) memory.UnmapRegion(base);
        result.segments.clear();
        return fail("SCE module_start offset is outside its PT_LOAD segment");
    }

    if (!ParseExports(memory, phdrs, mapped_bases, module_info, result)) {
        for (const auto base : mapped_regions) memory.UnmapRegion(base);
        result.segments.clear();
        result.exported_variables.clear();
        return fail("SCE export table or exported variable pointer is invalid");
    }

    if (!ParseImports(memory, phdrs, mapped_bases, module_info, options, result)) {
        for (const auto base : mapped_regions) memory.UnmapRegion(base);
        result.segments.clear();
        result.imported_functions.clear();
        result.imported_variables.clear();
        return fail("SCE import table is malformed or an import could not be patched");
    }

    result.loaded = true;
    result.can_start = result.module_start_va != 0 && result.unresolved_variables.empty() &&
                       result.unresolved_functions.empty();
    if (result.module_start_va == 0)
        result.error = "Segments loaded, but module_start is not present";
    else if (!result.unresolved_variables.empty() || !result.unresolved_functions.empty())
        result.error = "Segments loaded; unresolved function/variable imports remain";
    return result;
}
} // namespace darkz::cpu
