#pragma once

#include "renderer.hpp"

#ifdef _WIN32
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

namespace darkz::graphics {

class D3D11Renderer final : public Renderer {
public:
    D3D11Renderer() = default;
    ~D3D11Renderer() override;

    bool initialize(const RendererConfig& config, std::string& error) override;
    bool resize(std::uint32_t width, std::uint32_t height, std::string& error) override;
    bool begin_frame(float r, float g, float b, float a, std::string& error) override;
    bool present(std::string& error) override;
    void shutdown() noexcept override;

private:
    bool create_back_buffer(std::string& error);

    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> render_target_;
    bool vsync_ = true;
};

} // namespace darkz::graphics
#endif
