#include "graphics/angle_gles.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <array>
#include <cstdint>
#include <sstream>
#include <string>

namespace darkz::graphics {
namespace {

std::string EglError(const char* operation) {
    std::ostringstream out;
    out << operation << " failed (EGL error 0x" << std::hex
        << static_cast<unsigned int>(eglGetError()) << ")";
    return out.str();
}

bool TryBackend(EGLenum device_type,
                std::string& renderer,
                std::string& version,
                std::string& error) {
    const auto get_platform_display =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
            eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (!get_platform_display) {
        error = "ANGLE platform-display extension is unavailable.";
        return false;
    }

    const std::array<EGLint, 5> display_attributes{
        EGL_PLATFORM_ANGLE_TYPE_ANGLE,
        EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
        EGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE,
        static_cast<EGLint>(device_type),
        EGL_NONE
    };

    EGLDisplay display = get_platform_display(
        EGL_PLATFORM_ANGLE_ANGLE, EGL_DEFAULT_DISPLAY, display_attributes.data());
    if (display == EGL_NO_DISPLAY) {
        error = EglError("eglGetPlatformDisplayEXT");
        return false;
    }

    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(display, &major, &minor) != EGL_TRUE) {
        error = EglError("eglInitialize");
        return false;
    }

    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    const auto cleanup = [&] {
        if (display != EGL_NO_DISPLAY) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
            eglTerminate(display);
        }
    };

    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        error = EglError("eglBindAPI");
        cleanup();
        return false;
    }

    const std::array<EGLint, 15> config_attributes{
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE, EGL_NONE, EGL_NONE
    };
    EGLConfig config = nullptr;
    EGLint config_count = 0;
    if (eglChooseConfig(display, config_attributes.data(), &config, 1,
                        &config_count) != EGL_TRUE || config_count != 1) {
        error = EglError("eglChooseConfig");
        cleanup();
        return false;
    }

    const std::array<EGLint, 5> pbuffer_attributes{
        EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE
    };
    surface = eglCreatePbufferSurface(display, config, pbuffer_attributes.data());
    if (surface == EGL_NO_SURFACE) {
        error = EglError("eglCreatePbufferSurface");
        cleanup();
        return false;
    }

    const std::array<EGLint, 3> context_attributes{
        EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE
    };
    context = eglCreateContext(display, config, EGL_NO_CONTEXT,
                               context_attributes.data());
    if (context == EGL_NO_CONTEXT) {
        error = EglError("eglCreateContext");
        cleanup();
        return false;
    }

    if (eglMakeCurrent(display, surface, surface, context) != EGL_TRUE) {
        error = EglError("eglMakeCurrent");
        cleanup();
        return false;
    }

    const auto* renderer_string = glGetString(GL_RENDERER);
    const auto* version_string = glGetString(GL_VERSION);
    if (!renderer_string || !version_string) {
        error = "OpenGL ES context returned a null renderer/version string.";
        cleanup();
        return false;
    }
    renderer.assign(reinterpret_cast<const char*>(renderer_string));
    version.assign(reinterpret_cast<const char*>(version_string));

    glViewport(0, 0, 64, 64);
    glClearColor(0.12f, 0.35f, 0.72f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();

    std::array<std::uint8_t, 4> pixel{};
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    const GLenum gl_error = glGetError();
    const bool pixel_ok = gl_error == GL_NO_ERROR &&
        pixel[0] >= 20 && pixel[0] <= 45 &&
        pixel[1] >= 75 && pixel[1] <= 110 &&
        pixel[2] >= 160 && pixel[2] <= 205 &&
        pixel[3] >= 245;

    cleanup();
    if (!pixel_ok) {
        std::ostringstream out;
        out << "ANGLE rendered frame validation failed (GL error 0x"
            << std::hex << gl_error << ", pixel="
            << std::dec << static_cast<unsigned int>(pixel[0]) << ","
            << static_cast<unsigned int>(pixel[1]) << ","
            << static_cast<unsigned int>(pixel[2]) << ","
            << static_cast<unsigned int>(pixel[3]) << ").";
        error = out.str();
        return false;
    }
    return true;
}

} // namespace

bool RunAngleGlesOffscreenProbe(std::string& renderer,
                                std::string& version,
                                std::string& error) {
    renderer.clear();
    version.clear();
    error.clear();

    if (TryBackend(EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE,
                   renderer, version, error)) return true;

    const std::string hardware_error = error;
    if (TryBackend(EGL_PLATFORM_ANGLE_DEVICE_TYPE_WARP_ANGLE,
                   renderer, version, error)) {
        error.clear();
        return true;
    }

    error = "ANGLE D3D11 hardware backend failed: " + hardware_error +
            " | WARP fallback failed: " + error;
    return false;
}

} // namespace darkz::graphics
#else
namespace darkz::graphics {
bool RunAngleGlesOffscreenProbe(std::string&, std::string&, std::string& error) {
    error = "ANGLE D3D11 backend is available only on Windows.";
    return false;
}
} // namespace darkz::graphics
#endif
