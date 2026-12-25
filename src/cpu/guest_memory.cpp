#include "cpu/guest_memory.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace darkz::cpu {

GuestMemory::GuestMemory()
    : page_table_(std::make_unique<PageTable>()) {
    page_table_->fill(nullptr);
}

bool GuestMemory::MapRegion(std::uint32_t guest_base, std::size_t memory_size,
                            std::span<const std::uint8_t> initial_data) {
    if (memory_size == 0 || (guest_base & (PageSize - 1)) != 0 || initial_data.size() > memory_size)
        return false;

    if (memory_size > std::numeric_limits<std::size_t>::max() - (PageSize - 1))
        return false;
    const std::size_t mapped_size = (memory_size + PageSize - 1) & ~(PageSize - 1);
    const std::uint64_t end = static_cast<std::uint64_t>(guest_base) + mapped_size;
    if (end > (std::uint64_t{1} << 32))
        return false;

    const std::size_t first_page = guest_base >> Dynarmic::A32::UserConfig::PAGE_BITS;
    const std::size_t page_count = mapped_size / PageSize;
    for (std::size_t i = 0; i < page_count; ++i) {
        if ((*page_table_)[first_page + i] != nullptr)
            return false;
    }

    Region region;
    region.base = guest_base;
    region.size = memory_size;
    region.mapped_size = mapped_size;
    region.bytes = std::make_unique<std::uint8_t[]>(mapped_size);
    std::fill_n(region.bytes.get(), mapped_size, std::uint8_t{0});
    if (!initial_data.empty())
        std::memcpy(region.bytes.get(), initial_data.data(), initial_data.size());

    auto* backing = region.bytes.get();
    regions_.push_back(std::move(region));
    for (std::size_t i = 0; i < page_count; ++i)
        (*page_table_)[first_page + i] = backing + i * PageSize;
    return true;
}

bool GuestMemory::IsMapped(std::uint32_t address, std::size_t size) const noexcept {\n    return FindRegion(address, size) != nullptr;\n}\n\nbool GuestMemory::UnmapRegion(std::uint32_t guest_base) noexcept {
    const auto it = std::find_if(regions_.begin(), regions_.end(),
        [guest_base](const Region& region) { return region.base == guest_base; });
    if (it == regions_.end()) return false;
    const std::size_t first_page = it->base >> Dynarmic::A32::UserConfig::PAGE_BITS;
    const std::size_t page_count = it->mapped_size / PageSize;
    for (std::size_t i = 0; i < page_count; ++i)
        (*page_table_)[first_page + i] = nullptr;
    regions_.erase(it);
    return true;
}

const GuestMemory::Region* GuestMemory::FindRegion(std::uint32_t address, std::size_t size) const noexcept {
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    for (const auto& region : regions_) {
        const std::uint64_t region_end = static_cast<std::uint64_t>(region.base) + region.size;
        if (address >= region.base && end <= region_end)
            return &region;
    }
    return nullptr;
}

GuestMemory::Region* GuestMemory::FindRegion(std::uint32_t address, std::size_t size) noexcept {
    return const_cast<Region*>(std::as_const(*this).FindRegion(address, size));
}

template <typename T>
T GuestMemory::ReadValue(std::uint32_t address) const {
    T value{};
    if (const auto* region = FindRegion(address, sizeof(T))) {
        const auto offset = static_cast<std::size_t>(address - region->base);
        std::memcpy(&value, region->bytes.get() + offset, sizeof(T));
    }
    return value;
}

template <typename T>
bool GuestMemory::WriteValue(std::uint32_t address, T value) {
    if (auto* region = FindRegion(address, sizeof(T))) {
        const auto offset = static_cast<std::size_t>(address - region->base);
        std::memcpy(region->bytes.get() + offset, &value, sizeof(T));
        return true;
    }
    return false;
}

std::uint8_t GuestMemory::Read8(std::uint32_t a) const { return ReadValue<std::uint8_t>(a); }
std::uint16_t GuestMemory::Read16(std::uint32_t a) const { return ReadValue<std::uint16_t>(a); }
std::uint32_t GuestMemory::Read32(std::uint32_t a) const { return ReadValue<std::uint32_t>(a); }
std::uint64_t GuestMemory::Read64(std::uint32_t a) const { return ReadValue<std::uint64_t>(a); }

bool GuestMemory::Write8(std::uint32_t a, std::uint8_t v) { return WriteValue(a, v); }
bool GuestMemory::Write16(std::uint32_t a, std::uint16_t v) { return WriteValue(a, v); }
bool GuestMemory::Write32(std::uint32_t a, std::uint32_t v) { return WriteValue(a, v); }
bool GuestMemory::Write64(std::uint32_t a, std::uint64_t v) { return WriteValue(a, v); }

bool GuestMemory::WriteExclusive8(std::uint32_t a, std::uint8_t v, std::uint8_t expected) {
    if (Read8(a) != expected) return false;
    return Write8(a, v);
}
bool GuestMemory::WriteExclusive16(std::uint32_t a, std::uint16_t v, std::uint16_t expected) {
    if (Read16(a) != expected) return false;
    return Write16(a, v);
}
bool GuestMemory::WriteExclusive32(std::uint32_t a, std::uint32_t v, std::uint32_t expected) {
    if (Read32(a) != expected) return false;
    return Write32(a, v);
}
bool GuestMemory::WriteExclusive64(std::uint32_t a, std::uint64_t v, std::uint64_t expected) {
    if (Read64(a) != expected) return false;
    return Write64(a, v);
}

} // namespace darkz::cpu
