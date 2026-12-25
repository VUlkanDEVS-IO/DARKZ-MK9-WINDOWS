#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "cpu/generated_imports.hpp"

namespace darkz::cpu {
enum class ImportDomain {
    CxxRuntime, Libc, Kernel, Threading, Memory, FileIo, Fios,
    GraphicsGxm, Audio, Network, PlatformService, Unknown
};
enum class GxmOperation {
    Initialization, Context, ShaderProgram, Surface, SceneDraw,
    PipelineState, Texture, MemoryMapping, Synchronization, Other
};
struct ResolvedVitaImport {
    const ImportSymbol* symbol{};
    ImportDomain domain{ImportDomain::Unknown};
    GxmOperation gxm_operation{GxmOperation::Other};
};

ImportDomain ClassifyImportLibrary(std::string_view library) noexcept;
std::string_view ResolveVitaVariableName(std::uint32_t library_nid,\n                                         std::uint32_t variable_nid) noexcept;\nconst ImportSymbol* ResolveVitaImport(std::uint32_t library_nid,
                                     std::uint32_t function_nid) noexcept;
ResolvedVitaImport ResolveKernelImport(std::uint32_t function_nid) noexcept;
ResolvedVitaImport ResolveGxmImport(std::uint32_t function_nid) noexcept;
std::vector<const ImportSymbol*> EnumerateGxmImports();
} // namespace darkz::cpu
