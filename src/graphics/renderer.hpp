#pragma once

#include <cstdint>
#include <string>

namespace darkz::graphics {

struct RendererConfig {
    void* native_window = nullptr; // HWND on Windows; kept opaque at the public boundary.
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    bool enable_vsync = true;
};

class Renderer {
public:
    virtual ~Renderer() = default;
    virtual bool initialize(const RendererConfig& config, std::string& error) = 0;
    virtual bool resize(std::uint32_t width, std::uint32_t height, std::string& error) = 0;
    virtual bool begin_frame(float r, float g, float b, float a, std::string& error) = 0;
    virtual bool present(std::string& error) = 0;
    virtual void shutdown() noexcept = 0;
};

} // namespace darkz::graphics
