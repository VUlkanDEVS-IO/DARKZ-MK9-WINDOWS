#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <dynarmic/interface/A32/config.h>

namespace darkz::cpu {

class GuestMemory final {
public:
    static constexpr std::size_t PageSize = 1u << Dynarmic::A32::UserConfig::PAGE_BITS;
    using PageTable = std::array<std::uint8_t*, Dynarmic::A32::UserConfig::NUM_PAGE_TABLE_ENTRIES>;

    GuestMemory();

    bool MapRegion(std::uint32_t guest_base, std::size_t memory_size,
                   std::span<const std::uint8_t> initial_data = {});
    bool UnmapRegion(std::uint32_t guest_base) noexcept;\n    bool IsMapped(std::uint32_t address, std::size_t size = 1) const noexcept;

    std::uint8_t Read8(std::uint32_t address) const;
    std::uint16_t Read16(std::uint32_t address) const;
    std::uint32_t Read32(std::uint32_t address) const;
    std::uint64_t Read64(std::uint32_t address) const;

    bool Write8(std::uint32_t address, std::uint8_t value);
    bool Write16(std::uint32_t address, std::uint16_t value);
    bool Write32(std::uint32_t address, std::uint32_t value);
    bool Write64(std::uint32_t address, std::uint64_t value);

    bool WriteExclusive8(std::uint32_t address, std::uint8_t value, std::uint8_t expected);
    bool WriteExclusive16(std::uint32_t address, std::uint16_t value, std::uint16_t expected);
    bool WriteExclusive32(std::uint32_t address, std::uint32_t value, std::uint32_t expected);
    bool WriteExclusive64(std::uint32_t address, std::uint64_t value, std::uint64_t expected);

    PageTable* GetPageTable() noexcept { return page_table_.get(); }
    const PageTable* GetPageTable() const noexcept { return page_table_.get(); }

private:
    struct Region {
        std::uint32_t base{};
        std::size_t size{};
        std::size_t mapped_size{};
        std::unique_ptr<std::uint8_t[]> bytes;
    };

    const Region* FindRegion(std::uint32_t address, std::size_t size) const noexcept;
    Region* FindRegion(std::uint32_t address, std::size_t size) noexcept;

    template <typename T>
    T ReadValue(std::uint32_t address) const;

    template <typename T>
    bool WriteValue(std::uint32_t address, T value);

    std::unique_ptr<PageTable> page_table_;
    std::vector<Region> regions_;
};

} // namespace darkz::cpu
