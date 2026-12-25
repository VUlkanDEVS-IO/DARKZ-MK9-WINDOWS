#include "graphics/vita_gxm_hle.hpp"

#ifdef _WIN32
#include <algorithm>
#include <array>
#include <bit>
#include <bcrypt.h>
#include <limits>
#include <string>
#include <vector>
#include <iostream>
#include <thread>

namespace darkz::graphics {
namespace {
constexpr std::uint32_t SceGxmLibrary = 0xF76B66BDu;
constexpr std::uint32_t ErrorInvalidPointer = 0x802A0001u;
constexpr std::uint32_t ErrorInvalidValue = 0x802A0002u;
constexpr std::uint32_t ErrorNotInitialized = 0x802A0003u;
constexpr std::uint32_t ErrorOutOfMemory = 0x802A0004u;
constexpr std::uint32_t GxmContextMagic = 0x43584D47u;
constexpr std::uint32_t GxmRenderTargetMagic = 0x52584D47u;
constexpr wchar_t WindowClassName[] = L"DARKZ_VITA_GXM_HOST_WINDOW";

struct GxpProgramView {
    std::uint32_t base{};
    std::uint32_t size{};
    std::uint32_t flags{};
    std::uint32_t parameter_count{};
    std::uint32_t parameter_table{};
    std::uint32_t primary_program{};
    std::uint32_t primary_program_size{};
    std::uint32_t secondary_program{};
    std::uint32_t secondary_program_size{};
};

std::string ToHex(const std::array<UCHAR, 32>& digest) {
    constexpr char Hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto byte : digest) {
        result.push_back(Hex[(byte >> 4u) & 0x0Fu]);
        result.push_back(Hex[byte & 0x0Fu]);
    }
    return result;
}

bool Sha256(const std::uint8_t* bytes, std::size_t size, std::string& output) {
    output.clear();
    if (!bytes || size == 0 || size > std::numeric_limits<ULONG>::max()) return false;

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD object_size = 0;
    DWORD returned = 0;
    NTSTATUS status = BCryptOpenAlgorithmProvider(
        &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (status < 0) return false;

    status = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &returned, 0);
    if (status < 0 || object_size == 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return false;
    }

    std::vector<UCHAR> object(object_size);
    std::array<UCHAR, 32> digest{};
    status = BCryptCreateHash(algorithm, &hash, object.data(), object_size,
                              nullptr, 0, 0);
    if (status >= 0) {
        status = BCryptHashData(hash,
            const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(bytes)),
            static_cast<ULONG>(size), 0);
    }
    if (status >= 0)
        status = BCryptFinishHash(hash, digest.data(),
                                  static_cast<ULONG>(digest.size()), 0);

    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return false;
    output = ToHex(digest);
    return true;
}

bool HashGuestRange(cpu::GuestMemory& memory, std::uint32_t address,
                    std::uint32_t size, std::string& output) {
    output.clear();
    if (size == 0 || !memory.IsMapped(address, size)) return false;
    std::vector<std::uint8_t> bytes(size);
    for (std::uint32_t i = 0; i < size; ++i)
        bytes[i] = memory.Read8(address + i);
    return Sha256(bytes.data(), bytes.size(), output);
}

bool HashGuestProgram(cpu::GuestMemory& memory, const GxpProgramView& program,
                      std::vector<std::string>& hashes) {
    hashes.clear();
    std::string hash;
    if (HashGuestRange(memory, program.base, program.size, hash))
        hashes.push_back(std::move(hash));
    if (program.primary_program_size != 0 &&
        HashGuestRange(memory, program.primary_program,
                       program.primary_program_size, hash))
        hashes.push_back(std::move(hash));
    if (program.secondary_program_size != 0 &&
        HashGuestRange(memory, program.secondary_program,
                       program.secondary_program_size, hash))
        hashes.push_back(std::move(hash));
    if (program.primary_program_size != 0 &&
        program.secondary_program_size != 0) {
        std::vector<std::uint8_t> code;
        code.reserve(static_cast<std::size_t>(program.primary_program_size) +
                     program.secondary_program_size);
        for (std::uint32_t i = 0; i < program.primary_program_size; ++i)
            code.push_back(memory.Read8(program.primary_program + i));
        for (std::uint32_t i = 0; i < program.secondary_program_size; ++i)
            code.push_back(memory.Read8(program.secondary_program + i));
        if (Sha256(code.data(), code.size(), hash))
            hashes.push_back(std::move(hash));
    }
    return !hashes.empty();
}

bool ReadGuestString(cpu::GuestMemory& memory, std::uint32_t address,
                     std::string& value, std::size_t maximum = 1024) {
    value.clear();
    if (address == 0) return false;
    for (std::size_t i = 0; i < maximum; ++i) {
        const auto current = static_cast<std::uint64_t>(address) + i;
        if (current > std::numeric_limits<std::uint32_t>::max() ||
            !memory.IsMapped(static_cast<std::uint32_t>(current), 1)) return false;
        const auto ch = memory.Read8(static_cast<std::uint32_t>(current));
        if (ch == 0) return true;
        value.push_back(static_cast<char>(ch));
    }
    return false;
}

bool ReadGxpProgram(cpu::GuestMemory& memory, std::uint32_t address,
                   GxpProgramView& view) {
    constexpr std::uint32_t HeaderSize = 156u;
    constexpr std::uint32_t GxpMagic = 0x00505847u;
    if (address == 0 || !memory.IsMapped(address, HeaderSize) ||
        memory.Read32(address) != GxpMagic) return false;
    const auto major = memory.Read8(address + 4);
    const auto minor = memory.Read8(address + 5);
    const auto size = memory.Read32(address + 8);
    const auto count = memory.Read32(address + 36);
    if (major == 0 || minor < 4 || size < HeaderSize || size > 0x1000000u ||
        count > 0x10000u || !memory.IsMapped(address, size)) return false;
    std::uint32_t table{};
    if (count != 0) {
        const auto relative = static_cast<std::int32_t>(memory.Read32(address + 40));
        const auto target = static_cast<std::int64_t>(address) + 40 + relative;
        const auto bytes = static_cast<std::uint64_t>(count) * 16u;
        if (relative == 0 || target < address ||
            static_cast<std::uint64_t>(target) + bytes >
                static_cast<std::uint64_t>(address) + size ||
            target > std::numeric_limits<std::uint32_t>::max() ||
            !memory.IsMapped(static_cast<std::uint32_t>(target), static_cast<std::size_t>(bytes)))
            return false;
        table = static_cast<std::uint32_t>(target);
    }
    constexpr std::uint32_t MaximumProgramBytes = 0x1000000u;
    const auto primary_count = memory.Read32(address + 60u);
    const auto primary_relative = static_cast<std::int32_t>(memory.Read32(address + 64u));
    const auto primary_start = static_cast<std::int64_t>(address) + 64 + primary_relative;
    const auto primary_bytes = static_cast<std::uint64_t>(primary_count) * 8u;
    if (primary_count > (MaximumProgramBytes / 8u) ||
        primary_start < address ||
        static_cast<std::uint64_t>(primary_start) + primary_bytes >
            static_cast<std::uint64_t>(address) + size ||
        primary_start > std::numeric_limits<std::uint32_t>::max() ||
        (primary_bytes != 0 &&
         !memory.IsMapped(static_cast<std::uint32_t>(primary_start),
                          static_cast<std::size_t>(primary_bytes))))
        return false;

    const auto secondary_relative = static_cast<std::int32_t>(memory.Read32(address + 72u));
    const auto secondary_end_relative = static_cast<std::int32_t>(memory.Read32(address + 76u));
    const auto secondary_start = static_cast<std::int64_t>(address) + 72 + secondary_relative;
    const auto secondary_end = static_cast<std::int64_t>(address) + 76 + secondary_end_relative;
    if (secondary_start < address || secondary_end < secondary_start ||
        secondary_end > static_cast<std::int64_t>(address) + size ||
        secondary_start > std::numeric_limits<std::uint32_t>::max() ||
        secondary_end - secondary_start > MaximumProgramBytes ||
        (secondary_end > secondary_start &&
         !memory.IsMapped(static_cast<std::uint32_t>(secondary_start),
                          static_cast<std::size_t>(secondary_end - secondary_start))))
        return false;

    view = {address, size, memory.Read32(address + 20), count, table,
            static_cast<std::uint32_t>(primary_start),
            static_cast<std::uint32_t>(primary_bytes),
            static_cast<std::uint32_t>(secondary_start),
            static_cast<std::uint32_t>(secondary_end - secondary_start)};
    return true;
}

bool ReadGxpParameter(cpu::GuestMemory& memory, const GxpProgramView& program,
                      std::uint32_t index, std::uint32_t& address,
                      std::uint32_t* name_address = nullptr) {
    if (index >= program.parameter_count) return false;
    const auto entry64 = static_cast<std::uint64_t>(program.parameter_table) +
                         static_cast<std::uint64_t>(index) * 16u;
    if (entry64 > std::numeric_limits<std::uint32_t>::max()) return false;
    address = static_cast<std::uint32_t>(entry64);
    if (!memory.IsMapped(address, 16)) return false;
    const auto relative = static_cast<std::int32_t>(memory.Read32(address));
    const auto name64 = static_cast<std::int64_t>(address) + relative;
    if (name64 < program.base ||
        name64 >= static_cast<std::int64_t>(program.base) + program.size ||
        name64 > std::numeric_limits<std::uint32_t>::max()) return false;
    if (name_address) *name_address = static_cast<std::uint32_t>(name64);
    return true;
}
}

VitaGxmRuntime::VitaGxmRuntime(cpu::GuestMemory& memory) : memory_(memory) {}
VitaGxmRuntime::~VitaGxmRuntime() { Shutdown(); }

bool VitaGxmRuntime::LoadShaderDatabase(const std::filesystem::path& index_file,
                                        std::string& error) {
    shader_lookup_failures_ = 0;
    return shader_database_.Load(index_file, error);
}

LRESULT CALLBACK VitaGxmRuntime::WindowProc(HWND hwnd, UINT message,
                                             WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool VitaGxmRuntime::CreateHostWindow(std::string& error) {
    if (window_) return true;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &VitaGxmRuntime::WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = WindowClassName;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        error = "RegisterClassExW failed for the hidden Vita display window.";
        return false;
    }
    window_ = CreateWindowExW(0, WindowClassName, L"DARKZ Vita GXM",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 960, 544,
        nullptr, nullptr, instance, nullptr);
    if (!window_) {
        error = "CreateWindowExW failed for the hidden Vita display window.";
        return false;
    }
    ShowWindow(window_, SW_HIDE);
    return true;
}

bool VitaGxmRuntime::InitializeHostRenderer(std::string& error) {
    if (initialized_) return true;
    if (!CreateHostWindow(error)) return false;
    RendererConfig config{};
    config.native_window = window_;
    config.width = 960;
    config.height = 544;
    config.enable_vsync = false;
    if (!renderer_.initialize(config, error)) {
        DestroyWindow(window_);
        window_ = nullptr;
        return false;
    }
    initialized_ = true;
    return true;
}

std::uint32_t VitaGxmRuntime::AllocateGuestObject(std::uint32_t magic) {
    const auto address = next_guest_object_;
    if (static_cast<std::uint64_t>(address) + 0x1000u > 0x6E000000ull ||
        !memory_.MapRegion(address, 0x1000u)) return 0;
    next_guest_object_ += 0x1000u;
    memory_.Write32(address, magic);
    return address;
}

bool VitaGxmRuntime::MapUsse(
    std::uint32_t base, std::uint32_t size, std::uint32_t output_offset,
    std::uint32_t& next_offset,
    std::unordered_map<std::uint32_t, MemoryRegion>& regions) {
    if (base == 0 || size == 0 || !memory_.IsMapped(base, size) ||
        !memory_.IsMapped(output_offset, 4) || regions.contains(base)) return false;
    const auto aligned = (static_cast<std::uint64_t>(next_offset) + 15u) & ~15ull;
    const auto end = aligned + size;
    if (end > std::numeric_limits<std::uint32_t>::max()) return false;
    const auto offset = static_cast<std::uint32_t>(aligned);
    if (!memory_.Write32(output_offset, offset)) return false;
    regions.emplace(base, MemoryRegion{size, 0, offset});
    next_offset = static_cast<std::uint32_t>(end);
    return true;
}

void VitaGxmRuntime::Shutdown() noexcept {
    renderer_.shutdown();
    if (window_) {
        DestroyWindow(window_);
        window_ = nullptr;
    }
    for (const auto& [handle, context] : contexts_) {
        (void)context;
        memory_.UnmapRegion(handle);
    }
    for (const auto& [handle, target] : render_targets_) {
        (void)target;
        memory_.UnmapRegion(handle);
    }
    for (const auto& [handle, patcher] : shader_patchers_) {
        (void)patcher; memory_.UnmapRegion(handle);
    }
    for (const auto& [handle, program] : registered_programs_) {
        (void)program; memory_.UnmapRegion(handle);
    }
    for (const auto& [handle, program] : vertex_programs_) {
        (void)program; memory_.UnmapRegion(handle);
    }
    for (const auto& [handle, program] : fragment_programs_) {
        (void)program; memory_.UnmapRegion(handle);
    }
    if (notification_region_ != 0) memory_.UnmapRegion(notification_region_);
    contexts_.clear();
    render_targets_.clear();
    color_surfaces_.clear();
    for (const auto& [handle, value] : sync_objects_) {
        (void)value; memory_.UnmapRegion(handle);
    }
    sync_objects_.clear();
    shader_patchers_.clear();
    registered_programs_.clear();
    vertex_programs_.clear();
    fragment_programs_.clear();
    mapped_memory_.clear();
    vertex_usse_regions_.clear();
    fragment_usse_regions_.clear();
    parameter_buffer_.clear();
    initialized_ = false;
    parameter_buffer_size_ = 0;
    display_queue_pending_count_ = 0;
    active_context_ = 0;
    next_guest_object_ = 0x68000000u;
    next_vertex_usse_offset_ = 0;
    next_fragment_usse_offset_ = 0;
}

bool VitaGxmRuntime::Register(cpu::ImportDispatcher& dispatcher) {
    const auto add = [&dispatcher](std::uint32_t nid, cpu::ImportDispatcher::Handler handler) {
        return dispatcher.RegisterNid(SceGxmLibrary, nid, std::move(handler)).has_value();
    };
    bool ok = true;

    ok = add(0xB0F1E4ECu, [this](auto& r, auto& m) {
        constexpr std::uint32_t ParamsSize = 0x14u;
        constexpr std::uint32_t MinimumParameterBuffer = 0x40000u;
        const auto params = r[0];
        if (!m.IsMapped(params, ParamsSize)) { r[0] = ErrorInvalidPointer; return; }
        const auto flags = m.Read32(params);
        const auto pending = m.Read32(params + 4);
        const auto callback = m.Read32(params + 8);
        const auto callback_data_size = m.Read32(params + 12);
        const auto parameter_buffer_size = m.Read32(params + 16);
        if (flags != 0 || pending == 0 || pending > 4 ||
            parameter_buffer_size < MinimumParameterBuffer ||
            (callback != 0 && !m.IsMapped(callback, 2)) ||
            callback_data_size > 0x100000u) {
            r[0] = ErrorInvalidValue; return;
        }
        try { parameter_buffer_.resize(parameter_buffer_size); }
        catch (...) { r[0] = ErrorOutOfMemory; return; }
        std::string error;
        if (!InitializeHostRenderer(error)) {
            parameter_buffer_.clear();
            r[0] = ErrorInvalidValue; return;
        }
        if (!m.IsMapped(notification_region_, 0x1000u)) {
            if (!m.MapRegion(notification_region_, 0x1000u)) {
                renderer_.shutdown();
                if (window_) { DestroyWindow(window_); window_ = nullptr; }
                initialized_ = false;
                parameter_buffer_.clear();
                r[0] = ErrorOutOfMemory; return;
            }
            for (std::uint32_t offset = 0; offset < 0x1000u; offset += 4)
                m.Write32(notification_region_ + offset, 0);
        }
        parameter_buffer_size_ = parameter_buffer_size;
        display_queue_pending_count_ = pending;
        r[0] = 0;
    }) && ok;
    ok = add(0x3D25FCE9u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 0x30u) || !m.IsMapped(r[1], 4u)) {
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x9F448E79u, [this](auto& r, auto& m) {
        const auto notification = r[0];
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        if (!m.IsMapped(notification, 8u)) { r[0] = ErrorInvalidPointer; return; }
        const auto address = m.Read32(notification);
        const auto expected = m.Read32(notification + 4);
        if (address < notification_region_ ||
            static_cast<std::uint64_t>(address) + 4u >
                static_cast<std::uint64_t>(notification_region_) + 0x1000u ||
            ((address - notification_region_) & 3u) != 0) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (m.Read32(address) != expected &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        r[0] = m.Read32(address) == expected ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0x8BDE825Au, [this](auto& r, auto&) {
        r[0] = initialized_ ? notification_region_ : 0u;
    }) && ok;
    ok = add(0xB627DE66u, [this](auto& r, auto&) {
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        Shutdown(); r[0] = 0;
    }) && ok;

    // GXM GPU-visible memory mappings. The host D3D11 backend consumes these
    // ranges through explicit copies; mapping itself validates guest ownership.
    ok = add(0xC61E34FCu, [this](auto& r, auto& m) {
        const auto base = r[0], size = r[1], attributes = r[2];
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        if (base == 0 || size == 0 || attributes == 0 || (attributes & ~3u) != 0 ||
            !m.IsMapped(base, size) || mapped_memory_.contains(base)) {
            r[0] = ErrorInvalidValue; return;
        }
        mapped_memory_.emplace(base, MemoryRegion{size, attributes, 0});
        r[0] = 0;
    }) && ok;
    ok = add(0x828C68E8u, [this](auto& r, auto&) {
        r[0] = mapped_memory_.erase(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0xFA437510u, [this](auto& r, auto& m) {
        if (!initialized_ || !MapUsse(r[0], r[1], r[2], next_vertex_usse_offset_,
                                      vertex_usse_regions_)) {
            r[0] = ErrorInvalidValue; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x099134F5u, [this](auto& r, auto&) {
        r[0] = vertex_usse_regions_.erase(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0x008402C6u, [this](auto& r, auto& m) {
        if (!initialized_ || !MapUsse(r[0], r[1], r[2], next_fragment_usse_offset_,
                                      fragment_usse_regions_)) {
            r[0] = ErrorInvalidValue; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x80CCEDBBu, [this](auto& r, auto&) {
        r[0] = fragment_usse_regions_.erase(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;

    // Context and render-target objects are opaque guest handles with validated
    // backing memory. Actual shader translation/draw submission is a later layer.
    ok = add(0xE84CE5B4u, [this](auto& r, auto& m) {
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        const auto params = r[0], output = r[1];
        if (!m.IsMapped(params, 0x2Cu) || !m.IsMapped(output, 4)) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto host = m.Read32(params), host_size = m.Read32(params + 4);
        if (host == 0 || host_size < 0x800u || !m.IsMapped(host, host_size)) {
            r[0] = ErrorInvalidValue; return;
        }
        const std::array<std::uint32_t, 4> ptrs{
            m.Read32(params + 8), m.Read32(params + 16),
            m.Read32(params + 24), m.Read32(params + 32)};
        const std::array<std::uint32_t, 4> sizes{
            m.Read32(params + 12), m.Read32(params + 20),
            m.Read32(params + 28), m.Read32(params + 36)};
        for (std::size_t i = 0; i < ptrs.size(); ++i)
            if (sizes[i] != 0 && (ptrs[i] == 0 || !m.IsMapped(ptrs[i], sizes[i]))) {
                r[0] = ErrorInvalidValue; return;
            }
        const auto handle = AllocateGuestObject(GxmContextMagic);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        Context context{handle, host, host_size, ptrs[0], ptrs[1], ptrs[2], ptrs[3]};
        contexts_.emplace(handle, context);
        if (!m.Write32(output, handle)) {
            contexts_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0xEDDC5FB2u, [this](auto& r, auto& m) {
        const auto it = contexts_.find(r[0]);
        if (it == contexts_.end()) { r[0] = ErrorInvalidValue; return; }
        if (active_context_ == r[0]) active_context_ = 0;
        m.UnmapRegion(it->first); contexts_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(0x207AF96Bu, [this](auto& r, auto& m) {
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        const auto params = r[0], output = r[1];
        if (!m.IsMapped(params, 0x14u) || !m.IsMapped(output, 4)) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto width = m.Read16(params + 4);
        const auto height = m.Read16(params + 6);
        const auto scenes = m.Read16(params + 8);
        if (width == 0 || height == 0 || width > 4096 || height > 4096 ||
            scenes == 0 || scenes > 8) { r[0] = ErrorInvalidValue; return; }
        const auto handle = AllocateGuestObject(GxmRenderTargetMagic);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        render_targets_.emplace(handle, RenderTarget{handle, width, height, scenes});
        if (!m.Write32(output, handle)) {
            render_targets_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x0B94C50Au, [this](auto& r, auto& m) {
        const auto it = render_targets_.find(r[0]);
        if (it == render_targets_.end()) { r[0] = ErrorInvalidValue; return; }
        m.UnmapRegion(it->first); render_targets_.erase(it); r[0] = 0;
    }) && ok;

    ok = add(0x8734FF4Eu, [this](auto& r, auto&) {
        if (!initialized_ || !contexts_.contains(r[0])) { r[0] = ErrorInvalidValue; return; }
        active_context_ = r[0]; r[0] = 0;
    }) && ok;
    ok = add(0xFE300E2Fu, [this](auto& r, auto&) {
        if (!initialized_ || active_context_ != r[0]) { r[0] = ErrorInvalidValue; return; }
        active_context_ = 0; r[0] = 0;
    }) && ok;
    ok = add(0x0733D8AEu, [this](auto& r, auto&) {
        r[0] = initialized_ ? 0u : ErrorNotInitialized;
    }) && ok;
    ok = add(0xEC5C26B5u, [this](auto& r, auto&) {
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        std::string error;
        if (!renderer_.begin_frame(0.0f, 0.0f, 0.0f, 1.0f, error) ||
            !renderer_.present(error)) { r[0] = ErrorInvalidValue; return; }
        r[0] = 0;
    }) && ok;
    ok = add(0xB98C5B0Du, [this](auto& r, auto&) {
        r[0] = initialized_ ? 0u : ErrorNotInitialized;
    }) && ok;
    ok = add(0xB291C959u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 0x14u)) { r[0] = ErrorInvalidPointer; return; }
        const auto width = m.Read16(r[0] + 4);
        const auto height = m.Read16(r[0] + 6);
        if (width == 0 || height == 0) { r[0] = ErrorInvalidValue; return; }
        const auto size = static_cast<std::uint64_t>(width) * height * 4u;
        r[0] = static_cast<std::uint32_t>((size + 0xFFFu) & ~0xFFFull);
    }) && ok;

    // Color surfaces are stored in Vita guest memory as a 0x30-byte
    // descriptor. Keep a validated host-side view for the D3D11 surface cache.
    const auto color_bits_per_pixel = [](std::uint32_t format) -> std::uint32_t {
        switch (format & 0xF0800000u) {
        case 0x00000000u: case 0x00800000u: case 0x10800000u:
        case 0x30800000u: case 0x50800000u: case 0x60800000u:
        case 0xD0800000u: case 0xE0800000u: case 0x01000000u:
        case 0x11000000u: return 32;
        case 0x10000000u: return 24;
        case 0x30000000u: case 0x40000000u: case 0x50000000u:
        case 0x60000000u: case 0xF0000000u: case 0x20800000u:
        case 0x40800000u: case 0xA0800000u: case 0xB0800000u:
        case 0xC0800000u: return 16;
        case 0x80800000u: case 0x90800000u: return 8;
        case 0x21000000u: case 0x31000000u: case 0x41000000u: return 32;
        default: return 0;
        }
    };
    ok = add(0xED0F6E25u, [this, color_bits_per_pixel](auto& r, auto& m) {
        const auto surface = r[0], format = r[1], type = r[2], scale = r[3];
        const auto stack = r[13];
        if (!m.IsMapped(surface, 0x30u) || !m.IsMapped(stack, 20u)) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto output_register = m.Read32(stack);
        const auto width = m.Read32(stack + 4);
        const auto height = m.Read32(stack + 8);
        const auto stride = m.Read32(stack + 12);
        const auto data = m.Read32(stack + 16);
        const auto bpp = color_bits_per_pixel(format);
        if (bpp == 0 || width == 0 || width > 4096 || height == 0 || height > 4096 ||
            stride < width || (stride & 1u) != 0 || (data & 3u) != 0 ||
            (type != 0 && type != 0x04000000u && type != 0x08000000u) ||
            scale > 1u || output_register > 1u) {
            r[0] = ErrorInvalidValue; return;
        }
        if ((type == 0x08000000u &&
             (width < 16 || height < 16 || !std::has_single_bit(width) || !std::has_single_bit(height))) ||
            (type == 0x04000000u && (width < 32 || height < 32))) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto bytes = (static_cast<std::uint64_t>(stride) * height * bpp + 7u) / 8u;
        if (bytes == 0 || bytes > std::numeric_limits<std::uint32_t>::max() ||
            !m.IsMapped(data, static_cast<std::size_t>(bytes))) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto stride_bytes = static_cast<std::uint64_t>(stride) * bpp / 8u;
        const auto plain_linear = ((width + 7u) & ~7u) == stride;
        if (type == 0 && !plain_linear &&
            (bpp == 24 || stride_bytes < 4 || stride_bytes > 131072u)) {
            r[0] = ErrorInvalidValue; return;
        }
        for (std::uint32_t i = 0; i < 0x30u; i += 4) m.Write32(surface + i, 0);
        m.Write32(surface + 0x1Cu, output_register);
        color_surfaces_[surface] = ColorSurface{
            format, type, scale, output_register, width, height, stride, data,
            0, 0, width - 1, height - 1, true};
        r[0] = 0;
    }) && ok;
    ok = add(0x613639FAu, [this](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 0x30u)) { r[0] = ErrorInvalidPointer; return; }
        for (std::uint32_t i = 0; i < 0x30u; i += 4) m.Write32(r[0] + i, 0);
        color_surfaces_[r[0]] = ColorSurface{};
        r[0] = 0;
    }) && ok;
    ok = add(0x0E0EBB57u, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it != color_surfaces_.end() && it->second.enabled ? 1u : 0u;
    }) && ok;
    ok = add(0x2DB6026Cu, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it == color_surfaces_.end() ? 0u : it->second.data;
    }) && ok;
    ok = add(0xF3C1C6C6u, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it == color_surfaces_.end() ? ErrorInvalidValue : it->second.format;
    }) && ok;
    ok = add(0x52FDE962u, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it == color_surfaces_.end() ? ErrorInvalidValue : it->second.type;
    }) && ok;
    ok = add(0x6E3FA74Du, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it == color_surfaces_.end() ? ErrorInvalidValue : it->second.scale_mode;
    }) && ok;
    ok = add(0xF33D9980u, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        r[0] = it == color_surfaces_.end() ? ErrorInvalidValue : it->second.stride;
    }) && ok;
    ok = add(0x537CA400u, [this](auto& r, auto& m) {
        const auto it = color_surfaces_.find(r[0]);
        if (it == color_surfaces_.end() || (r[1] & 3u) != 0 ||
            !m.IsMapped(r[1], static_cast<std::size_t>(it->second.stride) * it->second.height * 4u)) {
            r[0] = ErrorInvalidValue; return;
        }
        it->second.data = r[1]; r[0] = 0;
    }) && ok;
    ok = add(0x5F9A3A16u, [this, color_bits_per_pixel](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        if (it == color_surfaces_.end() || color_bits_per_pixel(r[1]) == 0) {
            r[0] = ErrorInvalidValue; return;
        }
        it->second.format = r[1]; r[0] = 0;
    }) && ok;
    ok = add(0x6B96EDF7u, [this](auto& r, auto&) {
        const auto it = color_surfaces_.find(r[0]);
        if (it == color_surfaces_.end() || r[1] > 1u) { r[0] = ErrorInvalidValue; return; }
        it->second.scale_mode = r[1]; r[0] = 0;
    }) && ok;
    ok = add(0x45027BABu, [this](auto& r, auto&) {
        r[0] = color_surfaces_.contains(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0xF5C89643u, [this](auto& r, auto&) {
        r[0] = color_surfaces_.contains(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0x200A96E1u, [this](auto& r, auto&) {
        r[0] = color_surfaces_.contains(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0xEE0B4DF0u, [this](auto& r, auto&) {
        r[0] = color_surfaces_.contains(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0x86456F7Bu, [this](auto& r, auto& m) {
        const auto it = color_surfaces_.find(r[0]);
        if (it == color_surfaces_.end() || !m.IsMapped(r[13], 4u)) { r[0] = ErrorInvalidValue; return; }
        it->second.clip_x_min = r[1]; it->second.clip_y_min = r[2];
        it->second.clip_x_max = r[3]; it->second.clip_y_max = m.Read32(r[13]);
        r[0] = 0;
    }) && ok;
    ok = add(0x07DFEE4Bu, [this](auto& r, auto& m) {
        const auto it = color_surfaces_.find(r[0]);
        if (it == color_surfaces_.end() || !m.IsMapped(r[1], 4) ||
            !m.IsMapped(r[2], 4) || !m.IsMapped(r[3], 4) || !m.IsMapped(r[13], 4)) {
            r[0] = ErrorInvalidValue; return;
        }
        m.Write32(r[1], it->second.clip_x_min);
        m.Write32(r[2], it->second.clip_y_min);
        m.Write32(r[3], it->second.clip_x_max);
        m.Write32(m.Read32(r[13]), it->second.clip_y_max);
        r[0] = 0;
    }) && ok;

    ok = add(0x6A6013E1u, [this](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u)) { r[0] = ErrorInvalidPointer; return; }
        const auto handle = AllocateGuestObject(0x53594E43u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        sync_objects_.emplace(handle, 0);
        if (!m.Write32(r[0], handle)) {
            sync_objects_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x889AE88Cu, [this](auto& r, auto& m) {
        const auto it = sync_objects_.find(r[0]);
        if (it == sync_objects_.end()) { r[0] = ErrorInvalidValue; return; }
        m.UnmapRegion(it->first); sync_objects_.erase(it); r[0] = 0;
    }) && ok;

    ok = add(0xE1CA72AEu, [this](auto& r, auto&) {
        const auto it = contexts_.find(active_context_);
        if (it == contexts_.end()) { r[0] = ErrorNotInitialized; return; }
        if (r[0] > 2u) { r[0] = ErrorInvalidValue; return; }
        it->second.cull_mode = r[0];
        r[0] = 0;
    }) && ok;

    // Depth/stencil descriptor is exactly five 32-bit words in Vita ABI.
    // The packed first word follows the hardware-visible bitfield layout.
    ok = add(0xCA9D41D1u, [](auto& r, auto& m) {
        const auto surface = r[0], format = r[1], type = r[2], stride = r[3];
        const auto stack = r[13];
        if (!m.IsMapped(surface, 20u) || !m.IsMapped(stack, 8u)) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto depth_data = m.Read32(stack);
        const auto stencil_data = m.Read32(stack + 4);
        std::uint32_t depth_bpp{};
        bool needs_stencil{};
        switch (format) {
        case 0x00044000u: case 0x000CC000u: depth_bpp = 4; break; // DF32 / DF32M
        case 0x00022000u: depth_bpp = 1; needs_stencil = true; break; // S8
        case 0x00066000u: case 0x000EE000u: case 0x01266000u:
            depth_bpp = 4; needs_stencil = true; break;
        case 0x02444000u: depth_bpp = 2; break; // D16
        default: r[0] = ErrorInvalidValue; return;
        }
        if ((type != 0 && type != 0x00011000u) || stride < 32u ||
            stride > 8192u || (stride & 31u) != 0 ||
            depth_data == 0 || (depth_data & 3u) != 0 ||
            (needs_stencil && (stencil_data == 0 || (stencil_data & 3u) != 0)) ||
            (!needs_stencil && stencil_data != 0)) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto depth_bytes = static_cast<std::uint64_t>(stride) * depth_bpp;
        const auto stencil_bytes = static_cast<std::uint64_t>(stride);
        if (depth_bytes > std::numeric_limits<std::uint32_t>::max() ||
            !m.IsMapped(depth_data, static_cast<std::size_t>(depth_bytes)) ||
            (needs_stencil && !m.IsMapped(stencil_data, static_cast<std::size_t>(stencil_bytes)))) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto packed = 1u | (((stride / 32u) - 1u) << 3) |
            (((type >> 12) & 0x11u) << 12) |
            (((format >> 12) & 0x7EEu) << 12) | 0x00100000u;
        m.Write32(surface, packed);
        m.Write32(surface + 4, depth_data);
        m.Write32(surface + 8, stencil_data);
        m.Write32(surface + 12, std::bit_cast<std::uint32_t>(1.0f));
        m.Write32(surface + 16, 0x00000200u);
        r[0] = 0;
    }) && ok;
    ok = add(0xA41DB0D6u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        for (std::uint32_t i = 0; i < 20u; i += 4) m.Write32(r[0] + i, 0);
        m.Write32(r[0] + 12, std::bit_cast<std::uint32_t>(1.0f));
        r[0] = 0;
    }) && ok;
    ok = add(0x082200E1u, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 20u) && (m.Read32(r[0]) & 0x00100000u) != 0 ? 1u : 0u;
    }) && ok;
    ok = add(0x8504038Du, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = ((m.Read32(r[0]) >> 12) & 0x7EEu) << 12;
    }) && ok;
    ok = add(0x11628789u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = (((m.Read32(r[0]) >> 3) & 0xFFu) + 1u) * 32u;
    }) && ok;
    ok = add(0x269B56BEu, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 16u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = m.Read32(r[0] + 12);
    }) && ok;
    ok = add(0x32F280F0u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 16u)) { r[0] = ErrorInvalidPointer; return; }
        m.Write32(r[0] + 12, r[1]); r[0] = 0;
    }) && ok;
    ok = add(0xAAFC062Bu, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = m.Read32(r[0] + 16) & 0xFFu;
    }) && ok;
    ok = add(0xF5D3F3E8u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        auto value = m.Read32(r[0] + 16);
        value = (value & ~0xFFu) | (r[1] & 0xFFu);
        m.Write32(r[0] + 16, value); r[0] = 0;
    }) && ok;
    ok = add(0x85D4DEFEu, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = (m.Read32(r[0] + 16) >> 8) & 1u;
    }) && ok;
    ok = add(0xF28A688Au, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 20u)) { r[0] = ErrorInvalidPointer; return; }
        auto value = m.Read32(r[0] + 16);
        value = (value & ~(1u << 8)) | ((r[1] & 1u) << 8);
        m.Write32(r[0] + 16, value); r[0] = 0;
    }) && ok;
    ok = add(0x0C44ACD7u, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u) || r[1] > 2u) { r[0] = ErrorInvalidValue; return; }
        auto value = m.Read32(r[0]);
        value = (value & ~(1u << 1)) | ((r[1] != 0 ? 1u : 0u) << 1);
        m.Write32(r[0], value); r[0] = 0;
    }) && ok;
    ok = add(0x2F5CC20Cu, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = (m.Read32(r[0]) >> 1) & 1u;
    }) && ok;
    ok = add(0x12AAA7AFu, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u) || r[1] > 2u) { r[0] = ErrorInvalidValue; return; }
        auto value = m.Read32(r[0]);
        value = (value & ~(1u << 2)) | ((r[1] != 0 ? 1u : 0u) << 2);
        m.Write32(r[0], value); r[0] = 0;
    }) && ok;
    ok = add(0x544AA05Au, [](auto& r, auto& m) {
        if (!m.IsMapped(r[0], 4u)) { r[0] = ErrorInvalidPointer; return; }
        r[0] = (m.Read32(r[0]) >> 2) & 1u;
    }) && ok;

    // GXP program reflection. GXP pointers are self-relative; the parser
    // validates the 156-byte header and 16-byte parameter records before use.
    ok = add(0xED8B6C69u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0xBF5E2090u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? view.size : 0u;
    }) && ok;
    ok = add(0x04BB3C59u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? (view.flags & 1u) : ErrorInvalidValue;
    }) && ok;
    ok = add(0x029B4F1Cu, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? ((view.flags >> 3) & 1u) : 0u;
    }) && ok;
    ok = add(0x89613EF2u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? ((view.flags >> 4) & 1u) : 0u;
    }) && ok;
    ok = add(0xE63C53D8u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? ((view.flags >> 5) & 1u) : 0u;
    }) && ok;
    ok = add(0x8FA3F9C3u, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? m.Read32(view.base + 100) * 4u : 0u;
    }) && ok;
    ok = add(0xD5D5FCCDu, [](auto& r, auto& m) {
        GxpProgramView view{};
        r[0] = ReadGxpProgram(m, r[0], view) ? view.parameter_count : 0u;
    }) && ok;
    ok = add(0x06FF9151u, [](auto& r, auto& m) {
        GxpProgramView view{}; std::uint32_t parameter{};
        r[0] = ReadGxpProgram(m, r[0], view) && ReadGxpParameter(m, view, r[1], parameter)
            ? parameter : 0u;
    }) && ok;
    ok = add(0x277794C4u, [](auto& r, auto& m) {
        GxpProgramView view{}; std::string wanted;
        if (!ReadGxpProgram(m, r[0], view) || !ReadGuestString(m, r[1], wanted, 256)) {
            r[0] = 0; return;
        }
        r[0] = 0;
        for (std::uint32_t i = 0; i < view.parameter_count; ++i) {
            std::uint32_t parameter{}, name{};
            std::string candidate;
            if (ReadGxpParameter(m, view, i, parameter, &name) &&
                ReadGuestString(m, name, candidate, 256) && candidate == wanted) {
                r[0] = parameter; return;
            }
        }
    }) && ok;
    ok = add(0x633CAA54u, [](auto& r, auto& m) {
        GxpProgramView view{};
        if (!ReadGxpProgram(m, r[0], view)) { r[0] = 0; return; }
        const auto semantic = r[1], semantic_index = r[2];
        r[0] = 0;
        for (std::uint32_t i = 0; i < view.parameter_count; ++i) {
            std::uint32_t parameter{};
            if (ReadGxpParameter(m, view, i, parameter) &&
                m.Read8(parameter + 6) == semantic &&
                m.Read8(parameter + 7) == semantic_index) {
                r[0] = parameter; return;
            }
        }
    }) && ok;
    ok = add(0x6E61DDF5u, [](auto& r, auto& m) {
        GxpProgramView view{};
        if (!ReadGxpProgram(m, r[0], view) || r[1] < view.parameter_table ||
            r[1] >= static_cast<std::uint64_t>(view.parameter_table) +
                    static_cast<std::uint64_t>(view.parameter_count) * 16u ||
            ((r[1] - view.parameter_table) % 16u) != 0) {
            r[0] = ErrorInvalidValue; return;
        }
        r[0] = (r[1] - view.parameter_table) / 16u;
    }) && ok;
    ok = add(0x1997DC17u, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? (m.Read8(r[0] + 4) & 0x0Fu) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0x7B9023C3u, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? ((m.Read8(r[0] + 4) >> 4) & 0x0Fu) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0xBD2998D1u, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? (m.Read8(r[0] + 5) & 0x0Fu) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0xBB58267Du, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? ((m.Read8(r[0] + 5) >> 4) & 0x0Fu) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0xE6D9C4CEu, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? m.Read8(r[0] + 6) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0xB85CC13Eu, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? m.Read8(r[0] + 7) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0xDBA8D061u, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? m.Read32(r[0] + 8) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0x5C79D59Au, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) ? m.Read32(r[0] + 12) : ErrorInvalidPointer;
    }) && ok;
    ok = add(0x6AF88A5Du, [](auto& r, auto& m) {
        const auto parameter = r[0];
        if (!m.IsMapped(parameter, 16)) { r[0] = 0; return; }
        const auto relative = static_cast<std::int32_t>(m.Read32(parameter));
        const auto name = static_cast<std::int64_t>(parameter) + relative;
        r[0] = name >= 0 && name <= std::numeric_limits<std::uint32_t>::max() &&
               m.IsMapped(static_cast<std::uint32_t>(name), 1)
            ? static_cast<std::uint32_t>(name) : 0u;
    }) && ok;
    ok = add(0xF7AA978Bu, [](auto& r, auto& m) {
        r[0] = m.IsMapped(r[0], 16) &&
               (m.Read8(r[0] + 4) & 0x0Fu) == 2u &&
               (m.Read8(r[0] + 7) & 0x10u) != 0 ? 1u : 0u;
    }) && ok;
    ok = add(0xE0E3B3F8u, [this](auto& r, auto&) {
        const auto it = fragment_programs_.find(r[0]);
        if (it == fragment_programs_.end()) { r[0] = 0; return; }
        const auto reg = registered_programs_.find(it->second.registered_program);
        r[0] = reg == registered_programs_.end() ? 0u : reg->second.program_address;
    }) && ok;
    ok = add(0xBC52320Eu, [this](auto& r, auto&) {
        const auto it = vertex_programs_.find(r[0]);
        if (it == vertex_programs_.end()) { r[0] = 0; return; }
        const auto reg = registered_programs_.find(it->second.registered_program);
        r[0] = reg == registered_programs_.end() ? 0u : reg->second.program_address;
    }) && ok;

    // Vita shader patcher object graph. This stage validates and preserves
    // guest program identities; actual Vita shader-to-HLSL translation is separate.
    ok = add(0x05032658u, [this](auto& r, auto& m) {
        if (!initialized_) { r[0] = ErrorNotInitialized; return; }
        const auto params = r[0], output = r[1];
        if (!m.IsMapped(params, 0x44u) || !m.IsMapped(output, 4u)) {
            r[0] = ErrorInvalidPointer; return;
        }
        const auto buffer = m.Read32(params + 0x14);
        const auto buffer_size = m.Read32(params + 0x18);
        const auto vertex_usse = m.Read32(params + 0x24);
        const auto vertex_usse_size = m.Read32(params + 0x28);
        const auto fragment_usse = m.Read32(params + 0x38);
        const auto fragment_usse_size = m.Read32(params + 0x3C);
        if (buffer == 0 || buffer_size < 0x1000u || !m.IsMapped(buffer, buffer_size) ||
            (vertex_usse_size != 0 && (vertex_usse == 0 || !m.IsMapped(vertex_usse, vertex_usse_size))) ||
            (fragment_usse_size != 0 && (fragment_usse == 0 || !m.IsMapped(fragment_usse, fragment_usse_size)))) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto handle = AllocateGuestObject(0x50544348u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        shader_patchers_.emplace(handle, ShaderPatcher{
            handle, m.Read32(params), buffer, buffer_size,
            vertex_usse, vertex_usse_size, fragment_usse, fragment_usse_size});
        if (!m.Write32(output, handle)) {
            shader_patchers_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0xEAA5B100u, [this, &m = memory_](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        if (it == shader_patchers_.end()) { r[0] = ErrorInvalidValue; return; }
        for (auto p = registered_programs_.begin(); p != registered_programs_.end();) {
            if (p->second.patcher == r[0]) { m.UnmapRegion(p->first); p = registered_programs_.erase(p); }
            else ++p;
        }
        for (auto p = vertex_programs_.begin(); p != vertex_programs_.end();) {
            if (p->second.patcher == r[0]) { m.UnmapRegion(p->first); p = vertex_programs_.erase(p); }
            else ++p;
        }
        for (auto p = fragment_programs_.begin(); p != fragment_programs_.end();) {
            if (p->second.patcher == r[0]) { m.UnmapRegion(p->first); p = fragment_programs_.erase(p); }
            else ++p;
        }
        m.UnmapRegion(it->first); shader_patchers_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(0x2B528462u, [this](auto& r, auto& m) {
        GxpProgramView view{};
        if (!shader_patchers_.contains(r[0]) || !ReadGxpProgram(m, r[1], view) ||
            !m.IsMapped(r[2], 4u)) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto handle = AllocateGuestObject(0x47525052u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }

        RegisteredProgram registered{handle, r[0], r[1], view.flags & 1u};
        const auto stage = (view.flags & 1u) != 0 ? "fragment" : "vertex";
        std::vector<std::string> candidate_hashes;
        if (shader_database_.ProgramCount() != 0 &&
            HashGuestProgram(m, view, candidate_hashes)) {
            for (const auto& candidate : candidate_hashes) {
                const auto* shader = shader_database_.Find(candidate, stage);
                if (!shader) continue;
                std::string source, shader_error;
                if (!shader_database_.ReadShader(candidate, stage, source, shader_error))
                    continue;
                registered.normalized_shader_hash = shader->hash;
                registered.shader_source = std::move(source);
                std::cout << "[GXM-SHADER] matched " << stage << " "
                          << shader->hash << " source_bytes="
                          << registered.shader_source.size() << "\\n";
                break;
            }
            if (registered.normalized_shader_hash.empty() &&
                shader_lookup_failures_ < 32u) {
                ++shader_lookup_failures_;
                std::cout << "[GXM-SHADER] no catalogue match stage=" << stage
                          << " gxp=0x" << std::hex << r[1] << std::dec << "\\n";
            }
        }

        registered_programs_.emplace(handle, std::move(registered));
        if (!m.Write32(r[2], handle)) {
            registered_programs_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0xF103AF8Au, [this](auto& r, auto& m) {
        const auto it = registered_programs_.find(r[1]);
        if (it == registered_programs_.end() || it->second.patcher != r[0]) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto used = std::any_of(vertex_programs_.begin(), vertex_programs_.end(),
            [&](const auto& item) { return item.second.registered_program == r[1]; }) ||
            std::any_of(fragment_programs_.begin(), fragment_programs_.end(),
            [&](const auto& item) { return item.second.registered_program == r[1]; });
        if (used) { r[0] = ErrorInvalidValue; return; }
        m.UnmapRegion(it->first); registered_programs_.erase(it); r[0] = 0;
    }) && ok;
    ok = add(0x630D4B2Eu, [this](auto& r, auto& m) {
        const auto it = registered_programs_.find(r[1]);
        if (it == registered_programs_.end() || it->second.patcher != r[0]) {
            r[0] = ErrorInvalidValue; return;
        }
        for (auto p = vertex_programs_.begin(); p != vertex_programs_.end();) {
            if (p->second.registered_program == r[1]) { m.UnmapRegion(p->first); p = vertex_programs_.erase(p); }
            else ++p;
        }
        for (auto p = fragment_programs_.begin(); p != fragment_programs_.end();) {
            if (p->second.registered_program == r[1]) { m.UnmapRegion(p->first); p = fragment_programs_.erase(p); }
            else ++p;
        }
        m.UnmapRegion(it->first); registered_programs_.erase(it); r[0] = 0;
    }) && ok;

    ok = add(0xB7BBA6D5u, [this](auto& r, auto& m) {
        const auto patcher = r[0], registered = r[1], attributes = r[2];
        const auto attribute_count = r[3], stack = r[13];
        if (!m.IsMapped(stack, 12u)) { r[0] = ErrorInvalidPointer; return; }
        const auto streams = m.Read32(stack);
        const auto stream_count = m.Read32(stack + 4);
        const auto output = m.Read32(stack + 8);
        const auto it = registered_programs_.find(registered);
        if (!shader_patchers_.contains(patcher) || it == registered_programs_.end() ||
            it->second.patcher != patcher || it->second.program_type != 0 ||
            attribute_count > 16 || stream_count > 16 ||
            (attribute_count != 0 && !m.IsMapped(attributes, attribute_count * 0x10u)) ||
            (stream_count != 0 && !m.IsMapped(streams, stream_count * 0x08u)) ||
            !m.IsMapped(output, 4u)) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto handle = AllocateGuestObject(0x56505247u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        vertex_programs_.emplace(handle, PatchedProgram{
            handle, patcher, registered, attributes, 1});
        if (!m.Write32(output, handle)) {
            vertex_programs_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0x4ED2E49Du, [this](auto& r, auto& m) {
        const auto patcher = r[0], registered = r[1], stack = r[13];
        if (!m.IsMapped(stack, 12u)) { r[0] = ErrorInvalidPointer; return; }
        const auto blend_info = m.Read32(stack);
        const auto vertex_program = m.Read32(stack + 4);
        const auto output = m.Read32(stack + 8);
        const auto it = registered_programs_.find(registered);
        if (!shader_patchers_.contains(patcher) || it == registered_programs_.end() ||
            it->second.patcher != patcher || it->second.program_type != 1 ||
            (blend_info != 0 && !m.IsMapped(blend_info, 0x10u)) ||
            (vertex_program != 0 && !vertex_programs_.contains(vertex_program)) ||
            !m.IsMapped(output, 4u)) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto handle = AllocateGuestObject(0x46505247u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        fragment_programs_.emplace(handle, PatchedProgram{
            handle, patcher, registered, blend_info, 1});
        if (!m.Write32(output, handle)) {
            fragment_programs_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;
    ok = add(0xA4433427u, [this](auto& r, auto& m) {
        const auto patcher = r[0], output = r[1];
        if (!shader_patchers_.contains(patcher) || !m.IsMapped(output, 4u)) {
            r[0] = ErrorInvalidValue; return;
        }
        const auto handle = AllocateGuestObject(0x46504D55u);
        if (handle == 0) { r[0] = ErrorOutOfMemory; return; }
        fragment_programs_.emplace(handle, PatchedProgram{handle, patcher, 0, 0, 1});
        if (!m.Write32(output, handle)) {
            fragment_programs_.erase(handle); m.UnmapRegion(handle);
            r[0] = ErrorInvalidPointer; return;
        }
        r[0] = 0;
    }) && ok;

    const auto release_program = [this](bool vertex, auto& r, auto& m) {
        const auto patcher = r[0], handle = r[1];
        auto& table = vertex ? vertex_programs_ : fragment_programs_;
        const auto it = table.find(handle);
        if (it == table.end() || it->second.patcher != patcher) { r[0] = ErrorInvalidValue; return; }
        if (it->second.references > 1) --it->second.references;
        else { m.UnmapRegion(it->first); table.erase(it); }
        r[0] = 0;
    };
    ok = add(0xAC1FF2DAu, [release_program](auto& r, auto& m) mutable {
        release_program(true, r, m);
    }) && ok;
    ok = add(0xBE2743D1u, [release_program](auto& r, auto& m) mutable {
        release_program(false, r, m);
    }) && ok;

    const auto add_ref_program = [this](bool vertex, auto& r) {
        const auto patcher = r[0], handle = r[1];
        auto& table = vertex ? vertex_programs_ : fragment_programs_;
        const auto it = table.find(handle);
        if (it == table.end() || it->second.patcher != patcher) { r[0] = ErrorInvalidValue; return; }
        ++it->second.references; r[0] = 0;
    };
    ok = add(0x0FD1E589u, [add_ref_program](auto& r, auto&) mutable {
        add_ref_program(true, r);
    }) && ok;
    ok = add(0x4CD2D19Fu, [add_ref_program](auto& r, auto&) mutable {
        add_ref_program(false, r);
    }) && ok;

    ok = add(0x2C5550F0u, [this](auto& r, auto&) {
        const auto it = fragment_programs_.find(r[1]);
        r[0] = it != fragment_programs_.end() && it->second.patcher == r[0]
            ? it->second.references : 0u;
    }) && ok;
    ok = add(0xA1A16FF6u, [this](auto& r, auto&) {
        const auto it = vertex_programs_.find(r[1]);
        r[0] = it != vertex_programs_.end() && it->second.patcher == r[0]
            ? it->second.references : 0u;
    }) && ok;
    ok = add(0xC694D039u, [this](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        r[0] = it == shader_patchers_.end() ? 0u : it->second.buffer_memory_size;
    }) && ok;
    ok = add(0x7D2F83C1u, [this](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        r[0] = it == shader_patchers_.end() ? 0u : it->second.vertex_usse_size;
    }) && ok;
    ok = add(0x3C9DDB4Au, [this](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        r[0] = it == shader_patchers_.end() ? 0u : it->second.fragment_usse_size;
    }) && ok;
    ok = add(0x9DBBC71Cu, [this](auto& r, auto&) {
        r[0] = shader_patchers_.contains(r[0]) ? 0u : ErrorInvalidValue;
    }) && ok;
    ok = add(0xA949A803u, [this](auto& r, auto&) {
        const auto it = registered_programs_.find(r[0]);
        r[0] = it == registered_programs_.end() ? 0u : it->second.program_address;
    }) && ok;
    ok = add(0x96A7E6DDu, [this](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        r[0] = it == shader_patchers_.end() ? ErrorInvalidValue : it->second.user_data;
    }) && ok;
    ok = add(0xF9B8FCFDu, [this](auto& r, auto&) {
        const auto it = shader_patchers_.find(r[0]);
        if (it == shader_patchers_.end()) { r[0] = ErrorInvalidValue; return; }
        it->second.user_data = r[1]; r[0] = 0;
    }) && ok;

    return ok;
}

} // namespace darkz::graphics
#endif
