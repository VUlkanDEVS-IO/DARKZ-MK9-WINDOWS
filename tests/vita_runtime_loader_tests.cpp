#include "cpu/cxx_abi_hle.hpp"
#include "cpu/generated_imports.hpp"
#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "cpu/libc_hle.hpp"
#include "cpu/vita_elf_loader.hpp"
#include "cpu/vita_kernel_hle.hpp"
#include "cpu/vita_import_registry.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
bool Check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}
void Put16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v);
    b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
void Put32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[o + i] = static_cast<std::uint8_t>(v >> (i * 8));
}
bool Dispatch(darkz::cpu::ImportDispatcher& d, std::uint32_t lib, std::uint32_t nid,
              darkz::cpu::ImportDispatcher::Registers& r, darkz::cpu::GuestMemory& m) {
    const auto id = darkz::cpu::FindImportId(lib, nid);
    return id != 0 && d.Dispatch(id, r, m);
}
}

int main() {
    using namespace darkz::cpu;
    GuestMemory memory;
    std::array<std::uint8_t, 0x4000> initial{};
    if (!memory.MapRegion(0x1000, initial.size(), initial)) return 1;

    ImportDispatcher imports;
    if (!RegisterCoreLibcImports(imports)) return 2;
    CxxAbiRuntime cxx;
    if (!cxx.Register(imports)) {
        std::cerr << "C++ ABI registration failed\n";
        return 3;
    }
    VitaKernelRuntime kernel(memory);
    if (!kernel.Register(imports)) {
        std::cerr << "Kernel HLE registration failed\n";
        return 4;
    }

    if (!Check(EnumerateGxmImports().size() == 78, "GXM import catalog count mismatch")) return 12;
    const auto gxm_init = ResolveGxmImport(0xB0F1E4ECu);
    if (!Check(gxm_init.symbol && gxm_init.symbol->name == "sceGxmInitialize" &&
               gxm_init.gxm_operation == GxmOperation::Initialization, "GXM initialize NID resolution failed")) return 13;
    if (!Check(ResolveVitaVariableName(0xBE43BB07u, 0x3CE6109Du) == "_Ctype" &&
               ResolveVitaVariableName(0xF7629240u, 0xBFEF56B5u) == "_ZSt7nothrow",
               "imported variable NID resolution failed")) return 15;
    ImportDispatcher::Registers delay_regs{};
    if (!Check(Dispatch(imports, 0x859A24B1u, 0x4B675D05u, delay_regs, memory) &&
               delay_regs[0] == 0, "sceKernelDelayThread HLE contract failed")) return 16;
    const auto kernel_thread = ResolveKernelImport(0x0FB972F9u);
    if (!Check(kernel_thread.symbol && kernel_thread.symbol->name == "sceKernelGetThreadId",
               "kernel import NID resolution failed")) return 14;

    ImportDispatcher::Registers regs{};
    regs[0] = 0x1800;
    if (!memory.Write64(0x1800, 0) ||
        !Check(Dispatch(imports, 0xBE43BB07u, 0xD0310E31u, regs, memory), "guard acquire dispatch failed") ||
        !Check(regs[0] == 1 && memory.Read64(0x1800) == 2, "guard acquire state mismatch")) return 5;

    regs = {}; regs[0] = 0x1800;
    if (!Check(Dispatch(imports, 0xBE43BB07u, 0x4ED1056Fu, regs, memory), "guard release dispatch failed") ||
        !Check(memory.Read64(0x1800) == 1, "guard release did not mark initialized")) return 6;

    regs = {}; regs[0] = 0x81001000; regs[1] = 0x81002000; regs[2] = 0x1234;
    if (!Check(Dispatch(imports, 0xBE43BB07u, 0xEDC939E1u, regs, memory), "aeabi atexit dispatch failed") ||
        !Check(regs[0] == 0 && cxx.DestructorCount() == 1, "aeabi atexit registration mismatch")) return 7;
    if (!Check(cxx.Destructors()[0].function == 0x81002000 &&
               cxx.Destructors()[0].object == 0x81001000 &&
               cxx.Destructors()[0].dso == 0x1234, "destructor tuple mismatch")) return 8;

    regs = {};
    if (!Check(Dispatch(imports, 0xCAE9ACE6u, 0x0FB972F9u, regs, memory), "get thread id dispatch failed") ||
        !Check(regs[0] == 1, "synthetic main thread id mismatch")) return 9;

    // Minimal sectionless ET_SCE_EXEC with one PT_LOAD and two packed SCE
    // relocations (one 12-byte long ABS32 and one 8-byte short ABS32).
    std::vector<std::uint8_t> elf(0x914, 0);
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 1; elf[5] = 1; elf[6] = 1;
    Put16(elf, 16, 0xFE00); Put16(elf, 18, 40); Put32(elf, 20, 1);
    Put32(elf, 24, 0x100); Put32(elf, 28, 52);
    Put16(elf, 40, 52); Put16(elf, 42, 32); Put16(elf, 44, 2);

    // PT_LOAD #0
    Put32(elf, 52, 1); Put32(elf, 56, 0x100); Put32(elf, 60, 0x81000000);
    Put32(elf, 64, 0); Put32(elf, 68, 0x800); Put32(elf, 72, 0x1000);
    Put32(elf, 76, 5); Put32(elf, 80, 0x1000);
    // PT_SCE_RELA #1 (not a PT_LOAD segment)
    Put32(elf, 84, 0x60000000); Put32(elf, 88, 0x900); Put32(elf, 92, 0);
    Put32(elf, 96, 0); Put32(elf, 100, 20); Put32(elf, 104, 20);
    Put32(elf, 108, 0); Put32(elf, 112, 4);

    // sce_module_info at image_base + e_entry; module_start is image-relative.
    Put16(elf, 0x202, 0x0101);
    const char module_name[] = "DARKZ_TEST";
    for (std::size_t i = 0; i < sizeof(module_name); ++i)
        elf[0x204 + i] = static_cast<std::uint8_t>(module_name[i]);
    elf[0x21F] = 0;
    Put32(elf, 0x100 + 0x100 + 68, 0x200);

    // Long relocation: format=0, code=R_ARM_ABS32, symseg=0, datseg=0.
    Put32(elf, 0x900, 0x00000200); Put32(elf, 0x904, 0x300); Put32(elf, 0x908, 0x400);
    // Short relocation: format=1, code=R_ARM_ABS32, offset=0x500, addend=0x300.
    Put32(elf, 0x90C, 0x50000201); Put32(elf, 0x910, 0x30000000);

    VitaLoadOptions options{};
    options.patch_audited_function_imports = false;
    options.resolve_audited_variable_imports = false;
    const auto loaded = VitaElfLoader::Load(elf, memory, options);
    if (!Check(loaded.loaded, loaded.error.c_str()) ||
        !Check(loaded.can_start, "synthetic module should be startable") ||
        !Check(loaded.module_info_va == 0x81000100 && loaded.module_start_va == 0x81000200,
               "module-info/module_start translation mismatch") ||
        !Check(loaded.relocation_count == 2, "SCE relocation count mismatch") ||
        !Check(loaded.patched_function_imports == 0, "test disabled import patching but count is nonzero") ||
        !Check(memory.Read32(0x81000400) == 0x81000300, "long ABS32 relocation mismatch") ||
        !Check(memory.Read32(0x81000500) == 0x81000300, "short ABS32 relocation mismatch") ||
        !Check(memory.Read8(0x81000800) == 0, "PT_LOAD BSS was not zero-filled")) return 10;

    if (!memory.UnmapRegion(0x81000000)) {
        std::cerr << "ELF region rollback/unmap failed\n";
        return 11;
    }


    // Relocatable SCE module with a real export table, three relocated
    // export pointers, and a Thumb MOVW/MOVT address pair.
    std::vector<std::uint8_t> prx(0x948, 0);
    prx[0] = 0x7F; prx[1] = 'E'; prx[2] = 'L'; prx[3] = 'F';
    prx[4] = 1; prx[5] = 1; prx[6] = 1;
    Put16(prx, 16, 0xFE04); Put16(prx, 18, 40); Put32(prx, 20, 1);
    Put32(prx, 24, 0x100); Put32(prx, 28, 52);
    Put16(prx, 40, 52); Put16(prx, 42, 32); Put16(prx, 44, 2);
    Put32(prx, 52, 1); Put32(prx, 56, 0x100); Put32(prx, 60, 0x81000000);
    Put32(prx, 64, 0); Put32(prx, 68, 0x800); Put32(prx, 72, 0x900);
    Put32(prx, 76, 5); Put32(prx, 80, 0x1000);
    Put32(prx, 84, 0x60000000); Put32(prx, 88, 0x900);
    Put32(prx, 100, 72); Put32(prx, 104, 72); Put32(prx, 112, 4);

    // sce_module_info at segment 0 + 0x100.
    Put16(prx, 0x202, 0x0101);
    const char prx_name[] = "TESTMOD";
    for (std::size_t i = 0; i < sizeof(prx_name); ++i)
        prx[0x204 + i] = static_cast<std::uint8_t>(prx_name[i]);
    prx[0x21F] = 6;
    Put32(prx, 0x224, 0x200); // export_top
    Put32(prx, 0x228, 0x220); // export_end
    Put32(prx, 0x22C, 0x240); // import_top
    Put32(prx, 0x230, 0x2DC); // import_end
    Put32(prx, 0x244, 0x500); // module_start

    // Real packages contain 0x34-byte imports with observed descriptor
    // versions 1, 2 and 5. Keep all three variants in this regression fixture.
    for (const auto [at, version] : std::array<std::pair<std::size_t, std::uint16_t>, 3>{
             {{0x340, 1}, {0x374, 2}, {0x3A8, 5}}}) {
        Put16(prx, at, 0x34);
        Put16(prx, at + 2, version);
    }

    // One SceLibc-like exported variable: NID -> guest data address.
    Put16(prx, 0x300, 0x20); Put16(prx, 0x302, 1); Put16(prx, 0x304, 1);
    Put16(prx, 0x306, 0); Put16(prx, 0x308, 1);
    Put32(prx, 0x310, 0x12345678);
    Put32(prx, 0x314, 0x81000480);
    Put32(prx, 0x318, 0x81000400);
    Put32(prx, 0x31C, 0x81000410);
    Put32(prx, 0x500, 0xDEADBEEF);
    Put32(prx, 0x510, 0x81000420);
    Put32(prx, 0x520, 0xAABBCCDD);
    Put16(prx, 0x600, 0xF240); Put16(prx, 0x602, 0x0000); // MOVW r0, #0
    Put16(prx, 0x604, 0xF2C0); Put16(prx, 0x606, 0x0000); // MOVT r0, #0

    const auto put_long_reloc = [&prx](std::size_t at, std::uint32_t code,
                                       std::uint32_t addend, std::uint32_t offset) {
        Put32(prx, at, code << 8); Put32(prx, at + 4, addend); Put32(prx, at + 8, offset);
    };
    put_long_reloc(0x900, 2, 0x480, 0x214);
    put_long_reloc(0x90C, 2, 0x400, 0x218);
    put_long_reloc(0x918, 2, 0x410, 0x21C);
    put_long_reloc(0x924, 2, 0x420, 0x410);
    put_long_reloc(0x930, 47, 0x500, 0x500);
    put_long_reloc(0x93C, 48, 0x500, 0x504);

    GuestMemory module_memory;
    VitaLoadOptions prx_options{};
    prx_options.load_bias = -0x10000000ll;
    prx_options.patch_audited_function_imports = false;
    prx_options.resolve_audited_variable_imports = false;
    const auto prx_loaded = VitaElfLoader::Load(prx, module_memory, prx_options);
    const auto movw_imm = static_cast<std::uint16_t>(
        ((module_memory.Read16(0x71000500) & 0x000Fu) << 12) |
        ((module_memory.Read16(0x71000500) & 0x0400u) << 1) |
        ((module_memory.Read16(0x71000502) & 0x7000u) >> 4) |
        (module_memory.Read16(0x71000502) & 0x00FFu));
    const auto movt_imm = static_cast<std::uint16_t>(
        ((module_memory.Read16(0x71000504) & 0x000Fu) << 12) |
        ((module_memory.Read16(0x71000504) & 0x0400u) << 1) |
        ((module_memory.Read16(0x71000506) & 0x7000u) >> 4) |
        (module_memory.Read16(0x71000506) & 0x00FFu));
    if (!Check(prx_loaded.loaded, prx_loaded.error.c_str()) ||
        !Check(prx_loaded.module_name == "TESTMOD", "ET_SCE_RELEXEC module name mismatch") ||
        !Check(prx_loaded.module_start_va == 0x71000500, "ET_SCE_RELEXEC module_start bias mismatch") ||
        !Check(prx_loaded.relocation_count == 6, "ET_SCE_RELEXEC relocation count mismatch") ||
        !Check(prx_loaded.imported_functions.empty() && prx_loaded.imported_variables.empty(),
               "empty imports with descriptor versions 1/2/5 should parse cleanly") ||
        !Check(prx_loaded.exported_variables.size() == 1, "SCE variable export count mismatch") ||
        !Check(prx_loaded.exported_variables[0].library_nid == 0x12345678 &&
               prx_loaded.exported_variables[0].variable_nid == 0xDEADBEEF &&
               prx_loaded.exported_variables[0].guest_address == 0x71000420,
               "SCE variable export NID/address mismatch") ||
        !Check(module_memory.Read32(0x71000218) == 0x71000400 &&
               module_memory.Read32(0x7100021C) == 0x71000410 &&
               module_memory.Read32(0x71000410) == 0x71000420,
               "relocated SCE export pointer mismatch") ||
        !Check((static_cast<std::uint32_t>(movt_imm) << 16 | movw_imm) == 0x71000500,
               "Thumb MOVW/MOVT relocation mismatch")) return 17;
    if (!module_memory.UnmapRegion(0x71000000)) return 18;

    std::cout << "C++ ABI guards/destructor registration, kernel identity, PT_LOAD/BSS, "
                 "module_start and long/short SCE relocations passed\n";
    return 0;
}
