#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cpu/import_dispatcher.hpp"

namespace darkz::cpu {

class CxxAbiRuntime final {
public:
    struct Destructor {
        std::uint32_t function{};
        std::uint32_t object{};
        std::uint32_t dso{};
    };

    bool Register(ImportDispatcher& dispatcher);
    std::size_t DestructorCount() const noexcept { return destructors_.size(); }
    const std::vector<Destructor>& Destructors() const noexcept { return destructors_; }
    std::uint32_t MainDsoHandle() const noexcept { return main_dso_handle_; }

private:
    std::vector<Destructor> destructors_;
    std::uint32_t main_dso_handle_{};
};
} // namespace darkz::cpu
