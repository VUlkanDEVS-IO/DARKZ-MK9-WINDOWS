#include <cstddef>
#include <iostream>

int main() {
    static_assert(sizeof(void*) == 8,
                  "DARKZ Windows Build 001 currently targets 64-bit hosts.");

    if (sizeof(std::size_t) != 8) {
        std::cerr << "Expected a 64-bit size_t.\n";
        return 1;
    }

    std::cout << "Architecture contract passed: 64-bit host.\n";
    return 0;
}
