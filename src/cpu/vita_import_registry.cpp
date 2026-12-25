#include "cpu/vita_import_registry.hpp"

namespace darkz::cpu {
ImportDomain ClassifyImportLibrary(std::string_view library) noexcept {
    if (library == "SceLibc" || library == "SceLibm" || library == "SceLibstdcxx")
        return ImportDomain::Libc;
    if (library == "SceLibKernel") return ImportDomain::Kernel;
    if (library == "SceThreadmgr" || library == "SceFiber") return ImportDomain::Threading;
    if (library == "SceSysmem") return ImportDomain::Memory;
    if (library == "SceIofilemgr") return ImportDomain::FileIo;
    if (library == "SceFios2") return ImportDomain::Fios;
    if (library == "SceGxm") return ImportDomain::GraphicsGxm;
    if (library == "SceAudio" || library == "SceAudioIn" || library == "SceNgs" ||
        library == "SceAudiodecUser" || library == "SceVideodecUser")
        return ImportDomain::Audio;
    if (library == "SceNet" || library == "SceNetCtl" || library == "SceSsl" ||
        library == "SceHttp" || library == "SceNetAdhocMatching")
        return ImportDomain::Network;
    if (library == "SceNpBasic" || library == "SceNpMessage" || library == "SceNpTus" ||
        library == "SceNpManager" || library == "SceNpCommon" || library == "SceNpUtility" ||
        library == "SceNpTrophy" || library == "SceCommonDialog" || library == "SceAppMgr" ||
        library == "SceAppMgrUser" || library == "SceAppUtil" || library == "SceSysmodule")
        return ImportDomain::PlatformService;
    return ImportDomain::Unknown;
}

const ImportSymbol* ResolveVitaImport(std::uint32_t library_nid,
                                     std::uint32_t function_nid) noexcept {
    const auto id = FindImportId(library_nid, function_nid);
    return FindImportById(id);
}

ResolvedVitaImport ResolveKernelImport(std::uint32_t function_nid) noexcept {
    constexpr std::uint32_t LibraryNid = 0xCAE9ACE6u;
    const auto* symbol = ResolveVitaImport(LibraryNid, function_nid);
    return {symbol, symbol ? ImportDomain::Kernel : ImportDomain::Unknown, GxmOperation::Other};
}

ResolvedVitaImport ResolveGxmImport(std::uint32_t function_nid) noexcept {
    constexpr std::uint32_t LibraryNid = 0xF76B66BDu;
    const auto* symbol = ResolveVitaImport(LibraryNid, function_nid);
    if (!symbol) return {};
    const auto name = symbol->name;
    GxmOperation operation = GxmOperation::Other;
    if (name == "sceGxmInitialize" || name == "sceGxmTerminate")
        operation = GxmOperation::Initialization;
    else if (name == "sceGxmCreateContext")
        operation = GxmOperation::Context;
    else if (name.find("ShaderPatcher") != std::string_view::npos ||
             name.find("Program") != std::string_view::npos)
        operation = GxmOperation::ShaderProgram;
    else if (name.find("Surface") != std::string_view::npos ||
             name.find("RenderTarget") != std::string_view::npos)
        operation = GxmOperation::Surface;
    else if (name == "sceGxmBeginScene" || name == "sceGxmEndScene" ||
             name == "sceGxmDraw" || name == "sceGxmFinish" ||
             name == "sceGxmDisplayQueueAddEntry")
        operation = GxmOperation::SceneDraw;
    else if (name.find("Texture") != std::string_view::npos)
        operation = GxmOperation::Texture;
    else if (name.find("MapMemory") != std::string_view::npos ||
             name.find("UnmapMemory") != std::string_view::npos ||
             name.find("UsseMemory") != std::string_view::npos)
        operation = GxmOperation::MemoryMapping;
    else if (name.find("SyncObject") != std::string_view::npos ||
             name.find("Notification") != std::string_view::npos)
        operation = GxmOperation::Synchronization;
    else if (name.find("Set") == 0 || name.find("Reserve") == 0)
        operation = GxmOperation::PipelineState;
    return {symbol, ImportDomain::GraphicsGxm, operation};
}

std::vector<const ImportSymbol*> EnumerateGxmImports() {
    std::vector<const ImportSymbol*> result;
    for (const auto& symbol : kImportSymbols)
        if (symbol.library_nid == 0xF76B66BDu)
            result.push_back(&symbol);
    return result;
}
} // namespace darkz::cpu
