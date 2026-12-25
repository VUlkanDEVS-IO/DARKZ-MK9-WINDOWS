#include "d3d11_renderer.hpp"

#ifdef _WIN32
#include <array>
#include <sstream>

namespace darkz::graphics {
namespace {
std::string hresult_message(const char* operation, HRESULT result) {
    std::ostringstream out;
    out << operation << " failed (HRESULT 0x" << std::hex
        << static_cast<unsigned long>(result) << ')';
    return out.str();
}
}

D3D11Renderer::~D3D11Renderer() { shutdown(); }

bool D3D11Renderer::initialize(const RendererConfig& config, std::string& error) {
    shutdown();
    if (config.native_window == nullptr || config.width == 0 || config.height == 0) {
        error = "D3D11 requires a valid HWND and non-zero initial dimensions.";
        return false;
    }

    const auto hwnd = static_cast<HWND>(config.native_window);
    constexpr std::array<D3D_FEATURE_LEVEL, 3> levels{
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL selected{};
    UINT flags = 0;
#if defined(_DEBUG)
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
        &device_, &selected, &context_);
    if (FAILED(hr)) {
        // WARP keeps diagnostics and CI usable on machines without a hardware device.
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
            &device_, &selected, &context_);
    }
    if (FAILED(hr)) {
        error = hresult_message("D3D11CreateDevice", hr);
        shutdown();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = config.width;
    desc.BufferDesc.Height = config.height;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = hwnd;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    hr = device_.As(&dxgi_device);
    if (SUCCEEDED(hr)) hr = dxgi_device->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChain(device_.Get(), &desc, &swap_chain_);
    if (FAILED(hr)) {
        error = hresult_message("CreateSwapChain", hr);
        shutdown();
        return false;
    }

    vsync_ = config.enable_vsync;
    if (!create_back_buffer(error)) {
        shutdown();
        return false;
    }
    return true;
}

bool D3D11Renderer::create_back_buffer(std::string& error) {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer;
    HRESULT hr = swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(back_buffer.Get(), nullptr, &render_target_);
    if (FAILED(hr)) {
        error = hresult_message("CreateRenderTargetView", hr);
        return false;
    }
    return true;
}

bool D3D11Renderer::resize(std::uint32_t width, std::uint32_t height, std::string& error) {
    if (!swap_chain_) { error = "D3D11 renderer is not initialized."; return false; }
    if (width == 0 || height == 0) return true; // Minimized window.
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    render_target_.Reset();
    const HRESULT hr = swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) { error = hresult_message("ResizeBuffers", hr); return false; }
    return create_back_buffer(error);
}

bool D3D11Renderer::begin_frame(float r, float g, float b, float a, std::string& error) {
    if (!context_ || !render_target_) { error = "D3D11 renderer is not initialized."; return false; }
    const float color[4]{r, g, b, a};
    context_->OMSetRenderTargets(1, render_target_.GetAddressOf(), nullptr);
    context_->ClearRenderTargetView(render_target_.Get(), color);
    return true;
}

bool D3D11Renderer::present(std::string& error) {
    if (!swap_chain_) { error = "D3D11 renderer is not initialized."; return false; }
    const HRESULT hr = swap_chain_->Present(vsync_ ? 1U : 0U, 0);
    if (FAILED(hr)) { error = hresult_message("Present", hr); return false; }
    return true;
}

void D3D11Renderer::shutdown() noexcept {
    if (context_) context_->ClearState();
    render_target_.Reset();
    swap_chain_.Reset();
    context_.Reset();
    device_.Reset();
}

} // namespace darkz::graphics
#endif
