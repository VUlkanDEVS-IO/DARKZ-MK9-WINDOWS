#include "graphics/angle_gles.hpp"

#include <iostream>
#include <string>

int main() {
    std::string renderer;
    std::string version;
    std::string error;
    if (!darkz::graphics::RunAngleGlesOffscreenProbe(renderer, version, error)) {
        std::cerr << "angle_backend=failed\n" << error << '\n';
        return 1;
    }
    std::cout << "angle_backend=ready\n"
              << "renderer=" << renderer << '\n'
              << "version=" << version << '\n'
              << "offscreen_frame=validated\n";
    return 0;
}
