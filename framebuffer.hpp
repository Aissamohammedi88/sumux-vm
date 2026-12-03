// ============================================================================
//  SUMUX 1.0 — framebuffer.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  4K framebuffer + deterministic multi-thread bloom ([Tech #7] std::barrier)
//  + tone-map modes: PHOTON (additive emission), METAL (chrome specular),
//  PHOTO (filmic photographic).
// ============================================================================
#pragma once

#include <cstdint>
#include <span>
#include <vector>
#include <thread>
#include <barrier>
#include <atomic>

#include "../det/det_core.hpp"

namespace sumux::gfx {

enum class RenderMode : std::uint8_t { PHOTON = 0, METAL = 1, PHOTO = 2 };
inline constexpr const char* RENDER_MODE_NAMES[] = {"PHOTON", "METAL", "PHOTO"};

class Framebuffer {
public:
    explicit Framebuffer(det::ScreenGeometry geo) noexcept : geo_(geo) {
        pixels_.resize(geo.pixel_count());               // composed image
        events_.resize(geo.pixel_count());              // guest photon events
        std::fill(pixels_.begin(), pixels_.end(), 0u);
        std::fill(events_.begin(), events_.end(), 0u);
        bloom_.resize(geo.pixel_count());
    }

    [[nodiscard]] std::uint32_t* data()              noexcept { return pixels_.data(); }
    [[nodiscard]] std::uint32_t* events()            noexcept { return events_.data(); }
    [[nodiscard]] std::size_t    pixel_count() const noexcept { return geo_.pixel_count(); }
    [[nodiscard]] const det::ScreenGeometry& geometry() const noexcept { return geo_; }

    // ---------------------------------------------------------------
    // Deterministic bloom — fixed tile split, std::barrier phases,
    // every thread finishes in the same order every run ([Tech #7]).
    // ---------------------------------------------------------------
    void apply_bloom(std::size_t threads, int radius) noexcept {
        const std::size_t T = std::clamp<std::size_t>(threads, 1, 16);
        threads_ = T;                                  // partition source of truth
        // [Tech #15] relaxed atomics — weakest sufficient order
        std::atomic<std::uint64_t> touched{0};

        // phase 1: each thread accumulates photon energy into bloom_
        // phase 2: each thread mixes bloom_ into pixels_ deterministically
        // (partition is by fixed row tiles -> no data race on writes)
        std::barrier<> sync(T);            // [Tech #7] deterministic phase barrier

        std::vector<std::jthread> pool;
        pool.reserve(T - 1);
        for (std::size_t t = 1; t < T; ++t)
            pool.emplace_back([&, t]() { worker(t, radius, sync, touched); });
        worker(0, radius, sync, touched);
        for (auto& th : pool) th.join();
        (void)touched.load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------
    // Tone-map pass — mode selects the transfer curve.
    // ---------------------------------------------------------------
    void tone_map(RenderMode mode) noexcept {
        const std::uint32_t n = geo_.pixel_count();
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t p = pixels_[i];
            std::uint32_t r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
            switch (mode) {
            case RenderMode::PHOTON: {          // HDR gamma-2 curve: deep black,
                // field dots stay subtle, the core saturates to white
                r = (r * r + 127u) / 255u;  g = (g * g + 127u) / 255u;
                b = (b * b + 127u) / 255u;
                // blue-shifted highlight boost — cold photonic look
                b = sat(b + (255u - b) / 8u);
                break;
            }
            case RenderMode::METAL: {           // chrome: desaturate + spec highlight
                const std::uint32_t lum = (r * 30 + g * 59 + b * 11) / 100;
                r = sat(lum / 2 + r / 2);
                g = sat(lum / 2 + g / 2);
                b = sat(lum / 2 + b / 2);
                // anisotropic highlight boost on blue channel
                b = sat(b + (lum * lum) / 511);
                break;
            }
            case RenderMode::PHOTO: {           // filmic (Reinhard-ish, integer)
                r = sat((r * (255 + r / 4)) / (255 + r / 2));
                g = sat((g * (255 + g / 4)) / (255 + g / 2));
                b = sat((b * (255 + b / 4)) / (255 + b / 2));
                break;
            }
            }
            pixels_[i] = (r << 16) | (g << 8) | b;
        }
    }

    // ---------------------------------------------------------------
    // Optical PSF (point-spread function) — the "lens" of SUMUX.
    // The guest emits discrete photon detection events; this pass
    // convolves each event with an integer point-spread kernel, the
    // way a real optical system spreads a point source. Fully
    // deterministic: ascending source order, fixed integer weights.
    // ---------------------------------------------------------------
    void apply_psf(int radius) noexcept {
        const int R = radius;
        const std::uint32_t RR = std::uint32_t(R * R);

        // 1. collect the photon events written by the guest (from the
        //    event plane — the backdrop below never glows)
        std::vector<std::uint32_t> src;
        src.reserve(1 << 20);
        for (std::uint32_t i = 0; i < pixel_count(); ++i)
            if (events_[i] != 0) src.push_back(i);

        // 2. scatter the PSF of every event — channel-wise saturated.
        //    Event colours are read from the immutable event plane, so
        //    order of processing cannot change the result.
        for (const std::uint32_t i : src) {
            const std::uint32_t col = events_[i];
            const std::uint32_t x = i % geo_.width;
            const std::uint32_t y = i / geo_.width;
            const std::uint32_t r0 = (col >> 16) & 0xFF;
            const std::uint32_t g0 = (col >> 8) & 0xFF;
            const std::uint32_t b0 = col & 0xFF;
            for (int dy = -R; dy <= R; ++dy) {
                const long ny = long(y) + dy;
                if (ny < 0 || ny >= long(geo_.height)) continue;
                for (int dx = -R; dx <= R; ++dx) {
                    const long nx = long(x) + dx;
                    if (nx < 0 || nx >= long(geo_.width)) continue;
                    const std::uint32_t d2 = std::uint32_t(dx * dx + dy * dy);
                    if (d2 > RR) continue;
                    // linear falloff of squared distance — 64 at centre
                    const std::uint32_t w = 64u * (RR - d2) / RR;
                    if (w == 0) continue;
                    const std::size_t j = geo_.index(std::uint32_t(nx), std::uint32_t(ny));
                    const std::uint32_t cj = pixels_[j];
                    const std::uint32_t rj = (cj >> 16) & 0xFF;
                    const std::uint32_t gj = (cj >> 8) & 0xFF;
                    const std::uint32_t bj = cj & 0xFF;
                    pixels_[j] = (sat(rj + (r0 * w >> 6)) << 16)
                               | (sat(gj + (g0 * w >> 6)) << 8)
                               |  sat(bj + (b0 * w >> 6));
                }
            }
        }
    }

    // stars / faint grid backdrop — deterministic (mt19937 fixed seed) [Tech #17]
    void draw_backdrop(std::uint32_t seed, std::uint32_t stars) noexcept {
        det::DetRng rng(seed);
        for (std::uint32_t i = 0; i < stars; ++i) {
            const std::uint32_t x = rng.next() % geo_.width;
            const std::uint32_t y = rng.next() % geo_.height;
            const std::uint32_t c = rng.next() % 3;
            const std::uint32_t dim[] = {0x08141C, 0x0C2430, 0x061018};
            pixels_[geo_.index(x, y)] = dim[c];
        }
        // very faint photon grid every 480 px
        for (std::uint32_t y = 0; y < geo_.height; y += 480)
            for (std::uint32_t x = 0; x < geo_.width; ++x)
                pixels_[geo_.index(x, y)] = 0x040C10;
        for (std::uint32_t x = 0; x < geo_.width; x += 480)
            for (std::uint32_t y = 0; y < geo_.height; ++y)
                pixels_[geo_.index(x, y)] = 0x040C10;
    }

    [[nodiscard]] std::uint32_t crc() const noexcept {
        return det::Crc32::compute_words(
            std::span<const std::uint32_t>(pixels_.data(), pixels_.size()));
    }

private:
    static std::uint32_t sat(std::uint32_t v) noexcept { return v > 255 ? 255u : v; }

    void worker(std::size_t t, int radius,
                std::barrier<>& sync, std::atomic<std::uint64_t>& touched) noexcept {
        const std::size_t rows = geo_.height;
        // phase 1 — accumulate glow for my rows
        for (std::size_t y = my_top(t, rows); y < my_bottom(t, rows); ++y) {
            for (std::uint32_t x = 0; x < geo_.width; ++x) {
                std::uint32_t acc = 0;
                for (int dy = -radius; dy <= radius; dy += radius) {
                    for (int dx = -radius; dx <= radius; dx += radius) {
                        const long nx = long(x) + dx;
                        const long ny = long(y) + dy;
                        if (nx < 0 || ny < 0 ||
                            nx >= long(geo_.width) || ny >= long(rows)) continue;
                        acc += pixels_[geo_.index(std::uint32_t(nx), std::uint32_t(ny))];
                    }
                }
                bloom_[geo_.index(x, y)] = acc / (2 * radius + 1) * 2;
            }
        }
        touched.fetch_add(1, std::memory_order_relaxed);
        sync.arrive_and_wait();            // [Tech #7] deterministic barrier

        // phase 2 — mix glow in (additive, clamped), same row partition
        for (std::size_t y = my_top(t, rows); y < my_bottom(t, rows); ++y) {
            for (std::uint32_t x = 0; x < geo_.width; ++x) {
                const std::size_t i = geo_.index(x, y);
                const std::uint32_t g = bloom_[i];
                if (g == 0) continue;
                const std::uint32_t p = pixels_[i];
                const std::uint32_t r = sat(((p >> 16) & 0xFF) + ((g >> 16) & 0xFF) / 3);
                const std::uint32_t gr = sat(((p >> 8) & 0xFF) + ((g >> 8) & 0xFF) / 3);
                const std::uint32_t b = sat((p & 0xFF) + (g & 0xFF) / 3);
                pixels_[i] = (r << 16) | (gr << 8) | b;
            }
        }
    }

    // fixed tile partition — thread t owns rows [rows*t/T, rows*(t+1)/T)
    [[nodiscard]] std::size_t my_top(std::size_t t, std::size_t rows) const noexcept {
        return (rows * t) / threads_;
    }
    [[nodiscard]] std::size_t my_bottom(std::size_t t, std::size_t rows) const noexcept {
        return (rows * (t + 1)) / threads_;
    }
    std::size_t threads_ = 1;

public:
    void set_threads(std::size_t t) noexcept { threads_ = std::max<std::size_t>(t, 1); }

    det::ScreenGeometry geo_;
    std::vector<std::uint32_t> pixels_;
    std::vector<std::uint32_t> events_;
    std::vector<std::uint32_t> bloom_;
};

} // namespace sumux::gfx
