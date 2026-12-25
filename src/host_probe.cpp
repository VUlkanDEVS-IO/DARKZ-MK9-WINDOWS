#include <iostream>
#include <string_view>

int main() {
#if defined(_WIN32)
    constexpr std::string_view os = "Windows";
#else
    constexpr std::string_view os = "Non-Windows";
#endif

#if defined(_M_X64) || defined(__x86_64__)
    constexpr std::string_view arch = "x86_64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    constexpr std::string_view arch = "AArch64";
#elif defined(_M_IX86) || defined(__i386__)
    constexpr std::string_view arch = "x86";
#elif defined(__arm__) || defined(_M_ARM)
    constexpr std::string_view arch = "ARM32";
#else
    constexpr std::string_view arch = "unknown";
#endif

    std::cout << "DARKZ MK9 Windows Port - host probe\n"
              << "Operating system: " << os << '\n'
              << "Build architecture: " << arch << '\n'
              << "Pointer width: " << (sizeof(void*) * 8) << " bits\n"
              << "C++ standard: " << __cplusplus << '\n'
              << "Status: engineering diagnostic only; no game code is included.\n";

    return 0;
}
