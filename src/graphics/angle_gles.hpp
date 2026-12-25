#pragma once

#include <string>

namespace darkz::graphics {

// Runs an off-screen OpenGL ES 2.0 frame through ANGLE's Direct3D 11 backend.
// The hardware adapter is preferred; the Windows WARP adapter is used only
// when the hardware device cannot be created. This is a backend validation
// primitive for the game-specific Vita GXM translation layer.
bool RunAngleGlesOffscreenProbe(std::string& renderer,
                                std::string& version,
                                std::string& error);

} // namespace darkz::graphics
