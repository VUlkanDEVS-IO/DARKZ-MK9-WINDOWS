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
constexpr std::uint16_t EM_ARM = 40;
constexpr std::uint32_t R_ARM_NONE = 0;
constexpr std::uint32_t R_ARM_ABS32 = 2;
constexpr std::uint32_t R_ARM_REL32 = 3;
constexpr std::uint32_t R_ARM_V4BX = 40;
constexpr std::uint32_t R_ARM_TARGET1 = 38;
constexpr std::uint32_t R_ARM_TARGET2 = 41;
constexpr std::uint32_t R_ARM_PREL31 = 42;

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
bool AddBias(std::uint32_t value, std::uint32_t bias, std::uint32_t& result) {
    const auto sum = static_cast<std::uint64_t>(value) + bias;
    if (sum > std::numeric_limits<std::uint32_t>::max()) return false;
    result = static_cast<std::uint32_t>(sum);
    return true;
}
bool RelocateOne(std::uint32_t code, std::uint32_t place,
                 std::uint32_t symbol_base, std::uint32_t addend,
                 GuestMemory& memory, std::string& error) {
    const std::uint32_t symbol = symbol_base + addend;
    switch (code) {
    case R_ARM_NONE:
    case R_ARM_V4BX:
        return true;
    case R_ARM_ABS32:
    case R_ARM_TARGET1:
        if (!memory.Write32(place, symbol)) { error = "ABS32 relocation target is unmapped"; return false; }
        return true;
    case R_ARM_REL32:
    case R_ARM_TARGET2:
        if (!memory.Write32(place, symbol - place)) { error = "REL32 relocation target is unmapped"; return false; }
        return true;
    case R_ARM_PREL31: {
        const auto original = memory.Read32(place);
        const auto value = (original & 0x80000000u) | ((symbol - place) & 0x7FFFFFFFu);
        if (!memory.Write32(place, value)) { error = "PREL31 relocation target is unmapped"; return false; }
        return true;
    }
    default:
        error = "Unsupported Vita SCE relocation code " + std::to_string(code) +
                " (only NONE, ABS32, REL32, TARGET1/2, V4BX and PREL31 are implemented)";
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

            if (symseg >= phdrs.size() || datseg >= phdrs.size() ||
                phdrs[symseg].type != PT_LOAD || phdrs[datseg].type != PT_LOAD) {
                error = "SCE relocation references a non-loadable program segment";
                return false;
            }
            if (offset > phdrs[datseg].memsz || phdrs[datseg].memsz - offset < 4) {
                error = "SCE relocation offset is outside its data segment";
                return false;
            }
            const auto place64 = static_cast<std::uint64_t>(mapped_bases[datseg]) + offset;
            const auto symbol64 = static_cast<std::uint64_t>(mapped_bases[symseg]);
            if (place64 > UINT32_MAX || symbol64 > UINT32_MAX ||
                symbol64 + addend > UINT32_MAX) {
                error = "SCE relocation address overflow";
                return false;
            }
            if (!RelocateOne(code, static_cast<std::uint32_t>(place64),
                             static_cast<std::uint32_t>(symbol64), addend, memory, error))
                return false;
            ++applied;
            cursor += entry_size;
        }
    }
    return true;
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
    if (type != ET_SCE_EXEC)
        return fail("This loader currently accepts fixed-address ET_SCE_EXEC only; ET_SCE_RELEXEC needs segment-indexed module-info handling");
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
            return fail("PT_LOAD address overflow after load bias");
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
    // For this audited ET_SCE_EXEC, e_entry is the module-info offset relative
    // to the fixed image base; module_start in sce_module_info is another
    // image-relative offset (0x3194 for MK9Game_Retail).
    std::uint32_t module_info{};
    if (type == ET_SCE_EXEC && AddBias(image_base, entry, module_info) &&
        memory.Read16(module_info + 2) == 0x0101u &&
        memory.Read8(module_info + 31) <= 6u && memory.Read8(module_info + 4) != 0) {
        result.module_info_va = module_info;
        const auto module_start_offset = memory.Read32(module_info + 68);
        std::uint32_t start{};
        if (module_start_offset != 0 && AddBias(image_base, module_start_offset, start))
            result.module_start_va = start;
    }

    if (options.patch_audited_function_imports) {
        for (const auto& symbol : kImportSymbols) {
            std::uint32_t stub{};
            if (!AddBias(symbol.stub_va, options.load_bias, stub) ||
                !PatchArmImportStub(memory, stub, symbol.id)) {
                for (const auto base : mapped_regions) memory.UnmapRegion(base);
                result.segments.clear();
                return fail("Failed to patch an audited Vita import stub");
            }
            ++result.patched_function_imports;
        }
    }

    if (options.resolve_audited_variable_imports) {
    for (const auto& variable : kImportVariables) {
        std::uint32_t slot{};
        if (!AddBias(variable.entry_va, options.load_bias, slot)) {
            for (const auto base : mapped_regions) memory.UnmapRegion(base);
            result.segments.clear();
            return fail("Imported variable slot address overflow");
        }
        const auto address = options.resolve_variable
            ? options.resolve_variable(variable.library_nid, variable.variable_nid)
            : std::optional<std::uint32_t>{};
        if (!address) {
            result.unresolved_variables.emplace_back(variable.library_nid, variable.variable_nid);
            continue;
        }
        if (!memory.Write32(slot, *address)) {
            for (const auto base : mapped_regions) memory.UnmapRegion(base);
            result.segments.clear();
            return fail("Resolved imported variable slot is not mapped");
        }
    }

    }

    result.loaded = true;
    result.can_start = result.module_start_va != 0 && result.unresolved_variables.empty();
    if (result.module_start_va == 0)
        result.error = "Segments loaded, but the SCE module-info/module_start record was not validated";
    else if (!result.unresolved_variables.empty())
        result.error = "Segments loaded; imported variable addresses remain unresolved";
    return result;
}
} // namespace darkz::cpu
