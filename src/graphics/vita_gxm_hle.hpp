#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu/guest_memory.hpp"
#include "cpu/import_dispatcher.hpp"
#include "graphics/d3d11_renderer.hpp"
#include "graphics/gxm_shader_database.hpp"

namespace darkz::graphics {

class VitaGxmRuntime final {
public:
    explicit VitaGxmRuntime(cpu::GuestMemory& memory);
    ~VitaGxmRuntime();

    bool Register(cpu::ImportDispatcher& dispatcher);
    bool LoadShaderDatabase(const std::filesystem::path& index_file, std::string& error);
    const GxmShaderDatabase& ShaderDatabase() const noexcept { return shader_database_; }
    bool initialized() const noexcept { return initialized_; }
    void Shutdown() noexcept;

private:
    struct MemoryRegion {
        std::uint32_t size{};
        std::uint32_t attributes{};
        std::uint32_t usse_offset{};
    };
    struct Context {
        std::uint32_t guest_handle{};
        std::uint32_t host_memory{};
        std::uint32_t host_memory_size{};
        std::uint32_t vdm_memory{};
        std::uint32_t vertex_memory{};
        std::uint32_t fragment_memory{};
        std::uint32_t fragment_usse_memory{};
        std::uint32_t cull_mode{};
    };
    struct RenderTarget {
        std::uint32_t guest_handle{};
        std::uint32_t width{};
        std::uint32_t height{};
        std::uint32_t scenes_per_frame{};
    };
    struct ColorSurface {
        std::uint32_t format{};
        std::uint32_t type{};
        std::uint32_t scale_mode{};
        std::uint32_t output_register_size{};
        std::uint32_t width{};
        std::uint32_t height{};
        std::uint32_t stride{};
        std::uint32_t data{};
        std::uint32_t clip_x_min{};
        std::uint32_t clip_y_min{};
        std::uint32_t clip_x_max{};
        std::uint32_t clip_y_max{};
        bool enabled{};
    };
    struct ShaderPatcher {
        std::uint32_t guest_handle{};
        std::uint32_t user_data{};
        std::uint32_t buffer_memory{};
        std::uint32_t buffer_memory_size{};
        std::uint32_t vertex_usse_memory{};
        std::uint32_t vertex_usse_size{};
        std::uint32_t fragment_usse_memory{};
        std::uint32_t fragment_usse_size{};
    };
    struct RegisteredProgram {
        std::uint32_t guest_handle{};
        std::uint32_t patcher{};
        std::uint32_t program_address{};
        std::uint32_t program_type{};
        std::string normalized_shader_hash;
        std::string shader_source;
    };
    struct PatchedProgram {
        std::uint32_t guest_handle{};
        std::uint32_t patcher{};
        std::uint32_t registered_program{};
        std::uint32_t parameters{};
        std::uint32_t references{1};
    };

    bool InitializeHostRenderer(std::string& error);
    bool CreateHostWindow(std::string& error);
    std::uint32_t AllocateGuestObject(std::uint32_t magic);
    bool MapUsse(std::uint32_t base, std::uint32_t size,
                 std::uint32_t output_offset, std::uint32_t& next_offset,
                 std::unordered_map<std::uint32_t, MemoryRegion>& regions);
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

    cpu::GuestMemory& memory_;
    HWND window_{};
    D3D11Renderer renderer_;
    GxmShaderDatabase shader_database_;
    std::uint32_t shader_lookup_failures_{};
    bool initialized_{};
    std::uint32_t parameter_buffer_size_{};
    std::uint32_t display_queue_pending_count_{};
    std::uint32_t next_guest_object_{0x68000000u};
    std::uint32_t next_vertex_usse_offset_{};
    std::uint32_t next_fragment_usse_offset_{};
    std::uint32_t notification_region_{0x6E000000u};
    std::vector<std::uint8_t> parameter_buffer_;
    std::unordered_map<std::uint32_t, MemoryRegion> mapped_memory_;
    std::unordered_map<std::uint32_t, MemoryRegion> vertex_usse_regions_;
    std::unordered_map<std::uint32_t, MemoryRegion> fragment_usse_regions_;
    std::unordered_map<std::uint32_t, Context> contexts_;
    std::unordered_map<std::uint32_t, RenderTarget> render_targets_;
    std::unordered_map<std::uint32_t, ColorSurface> color_surfaces_;
    std::unordered_map<std::uint32_t, std::uint64_t> sync_objects_;
    std::unordered_map<std::uint32_t, ShaderPatcher> shader_patchers_;
    std::unordered_map<std::uint32_t, RegisteredProgram> registered_programs_;
    std::unordered_map<std::uint32_t, PatchedProgram> vertex_programs_;
    std::unordered_map<std::uint32_t, PatchedProgram> fragment_programs_;
    std::uint32_t active_context_{};
};

} // namespace darkz::graphics
#endif
