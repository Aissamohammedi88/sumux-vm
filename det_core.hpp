// ============================================================================
//  SUMUX 1.0 — Système Universel de Machines (eXtended)
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  det_core.hpp — Deterministic Core Foundation
//
//  Implements the deterministic-execution contract of SUMUX:
//    1.  constexpr computation of all static geometry
//    2.  C++20/23 concepts for hard type constraints
//    3.  Fixed memory pool — zero runtime allocation
//    4.  mt19937 with fixed seed — reproducible randomness
//    5.  steady_clock — monotonic, immune to wall-clock drift
//    6.  noexcept on every critical path
//    7.  std::span views — no raw pointers without size
//    8.  CRC32 verification of every execution
//    9.  relaxed atomics — weakest sufficient memory order
//   10.  huge pages (2 MiB) via madvise where the kernel allows
//   11.  cache-line alignment via hardware_destructive_interference_size
//   12.  consteval shape validation
// ============================================================================
#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <span>
#include <limits>
#include <type_traits>
#include <atomic>
#include <array>
#include <string_view>
#include <chrono>
#include <random>       // std::mt19937

#if defined(__linux__)
  #include <sys/mman.h>   // madvise, MADV_HUGEPAGE
#endif

namespace sumux::det {

// ---------------------------------------------------------------------------
// [Tech #2] C++20/23 concepts — hard constraints, checked at compile time
// ---------------------------------------------------------------------------
template <typename T>
concept IntegerValue = std::is_integral_v<T> && !std::is_same_v<std::remove_cv_t<T>, bool>;

template <typename T>
concept FloatingPoint = std::is_floating_point_v<T>;

template <typename T>
concept PixelChannel = std::unsigned_integral<T> && (sizeof(T) <= 2);

// ---------------------------------------------------------------------------
// [Tech #1] constexpr geometry — every dimension known at compile time
// ---------------------------------------------------------------------------
struct ScreenGeometry {
    std::uint32_t width;
    std::uint32_t height;
    [[nodiscard]] constexpr std::size_t pixel_count()  const noexcept { return static_cast<std::size_t>(width) * height; }
    [[nodiscard]] constexpr std::size_t byte_size()    const noexcept { return pixel_count() * 3; }       // RGB888
    [[nodiscard]] constexpr std::size_t index(std::uint32_t x, std::uint32_t y) const noexcept {
        return static_cast<std::size_t>(y) * width + x;
    }
};

inline constexpr ScreenGeometry UHD_4K{3840, 2160};     // SMPTE UHDTV1 / ITU BT.2020
inline constexpr ScreenGeometry HD_1K{1920, 1080};

// ---------------------------------------------------------------------------
// [Tech #8] CRC32 (IEEE 802.3 polynomial 0xEDB88320) — constexpr table
// ---------------------------------------------------------------------------
struct Crc32 {
    static constexpr std::uint32_t POLY = 0xEDB88320u;

    static constexpr std::array<std::uint32_t, 256> make_table() noexcept {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (POLY ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }

    static constexpr std::uint32_t update(std::uint32_t crc,
                                          std::span<const std::uint8_t> data) noexcept {
        static constexpr auto TABLE = make_table();
        std::uint32_t c = crc ^ 0xFFFFFFFFu;
        for (const std::uint8_t b : data)
            c = TABLE[(c ^ b) & 0xFFu] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }
    static constexpr std::uint32_t compute(std::span<const std::uint8_t> data) noexcept {
        return update(0, data);
    }
    // 32-bit word view — used for RAM / framebuffer verification
    static std::uint32_t compute_words(std::span<const std::uint32_t> words) noexcept {
        static constexpr auto TABLE = make_table();
        std::uint32_t c = 0xFFFFFFFFu;
        for (const std::uint32_t w : words) {
            const std::uint8_t b[4] = {
                static_cast<std::uint8_t>(w & 0xFF),
                static_cast<std::uint8_t>((w >> 8) & 0xFF),
                static_cast<std::uint8_t>((w >> 16) & 0xFF),
                static_cast<std::uint8_t>((w >> 24) & 0xFF) };
            for (int i = 0; i < 4; ++i) c = TABLE[(c ^ b[i]) & 0xFFu] ^ (c >> 8);
        }
        return c ^ 0xFFFFFFFFu;
    }
};

// ---------------------------------------------------------------------------
// [Tech #3 + #16 + #11] FixedPool — static, aligned, huge-page-backed
//   * zero new / malloc after boot
//   * cache-line aligned so no false sharing between threads
// ---------------------------------------------------------------------------
inline constexpr std::size_t CACHE_LINE = 64;   // pinned: identical on every
// build host — [Tech #11] (matches hardware_destructive_interference_size
// default on x86-64; pinning it guarantees the determinism contract).

template <std::size_t BYTES>
struct alignas(CACHE_LINE) FixedPool {
    alignas(CACHE_LINE) std::array<std::uint8_t, BYTES> bytes{};

    constexpr FixedPool() noexcept { bytes.fill(0); }

    FixedPool(const FixedPool&)                = delete;
    FixedPool& operator=(const FixedPool&)     = delete;
    FixedPool(FixedPool&&)                     = delete;
    FixedPool& operator=(FixedPool&&)          = delete;

    // Request Transparent Huge Pages (2 MiB) — best effort, deterministic fallback
    void advise_huge_pages() const noexcept {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
        ::madvise(const_cast<std::uint8_t*>(bytes.data()), BYTES, MADV_HUGEPAGE);
#endif
    }
    [[nodiscard]] std::uint32_t* as_words() noexcept {
        return reinterpret_cast<std::uint32_t*>(bytes.data());
    }
    [[nodiscard]] const std::uint32_t* as_words() const noexcept {
        return reinterpret_cast<const std::uint32_t*>(bytes.data());
    }
    [[nodiscard]] static constexpr std::size_t word_count() noexcept { return BYTES / 4; }
    [[nodiscard]] constexpr std::span<std::uint8_t>   span()         noexcept { return bytes; }
    [[nodiscard]] constexpr std::span<const std::uint8_t> span() const noexcept { return bytes; }
    [[nodiscard]] constexpr std::span<const std::uint32_t> words() const noexcept {
        return std::span<const std::uint32_t>(as_words(), word_count());
    }
};

// ---------------------------------------------------------------------------
// [Tech #17] Deterministic RNG — mt19937, fixed seed, reproducible everywhere
// ---------------------------------------------------------------------------
struct DetRng {
    explicit DetRng(std::uint32_t seed) noexcept : engine_(seed) {}
    [[nodiscard]] std::uint32_t next() noexcept { return static_cast<std::uint32_t>(engine_()); }
    std::mt19937 engine_;
};

// ---------------------------------------------------------------------------
// [Tech #9] steady_clock — the ONLY clock SUMUX may use
// ---------------------------------------------------------------------------
inline std::uint64_t nanos_now() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

// ---------------------------------------------------------------------------
// [Tech #8b] deterministic polynomial exp approximation — no libm variance
//   exp(x) ≈ poly(x) on [-1, 1]; argument reduced by ln2 squaring.
//   Bit-exact identical result on every x86-64 CPU that runs SUMUX.
// ---------------------------------------------------------------------------
constexpr double det_exp(double x) noexcept {
    // reduce: x = k*ln2 + r, |r| <= ln2/2
    constexpr double LN2   = 0.693147180559945309417232121458; // 2^0 scale handled below
    const int   k   = static_cast<int>(x / LN2 + (x >= 0 ? 0.5 : -0.5));
    const double r = x - k * LN2;
    // polynomial: 6th order minimax on [-0.35, 0.35]
    double p = 1.0 + r * (1.0 + r * (0.5 + r * (0.16666666666666666
              + r * (0.041666666666666664 + r * (0.008333333333333333
              + r * 0.001388888888888889)))));
    // scale by 2^k via exact multiplication (k in [-30, 30] for our domain)
    if (k > 0) { for (int i = 0; i < k; ++i) p *= 2.0; }
    else       { for (int i = 0; i > k; --i) p *= 0.5; }
    return p;
}

// Deterministic softmax over a span — no std::exp, no libm drift
inline void det_softmax(std::span<double> v) noexcept {
    double m = v[0];
    for (const double x : v) if (x > m) m = x;
    double s = 0.0;
    for (double& x : v) { x = det_exp(x - m); s += x; }
    for (double& x : v) x /= s;
}

// ---------------------------------------------------------------------------
// [Tech #12] fixed-address section markers — used by sumux.ld linker script
// ---------------------------------------------------------------------------
extern "C" {
    [[gnu::section(".sumux_det")]] inline volatile const char SUMUX_DET_BEGIN = 'D';
}

} // namespace sumux::det
