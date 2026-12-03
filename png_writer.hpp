// ============================================================================
//  SUMUX 1.0 — png_writer.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  Minimal deterministic PNG encoder (RGB888).
//  Uses zlib deflate when SUMUX_HAVE_ZLIB is defined; otherwise emits
//  stored (uncompressed) deflate blocks — both paths are fully portable.
// ============================================================================
#pragma once

#include <cstdint>
#include <span>
#include <cstdio>
#include <vector>
#include <array>

#include "../det/det_core.hpp"

#ifdef SUMUX_HAVE_ZLIB
  #include <zlib.h>
#endif

namespace sumux::gfx {

class PngWriter {
public:
    // pixels: linear array of 0x00RRGGBB values
    static bool write_rgb(const char* path, std::uint32_t w, std::uint32_t h,
                          std::span<const std::uint32_t> pixels) noexcept {
        std::FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        bool ok = write_rgb_stream(f, w, h, pixels);
        std::fclose(f);
        return ok;
    }

private:
    static void put32(std::FILE* f, std::uint32_t v) noexcept {
        const std::uint8_t b[4] = {std::uint8_t(v >> 24), std::uint8_t(v >> 16),
                                   std::uint8_t(v >> 8),  std::uint8_t(v)};
        std::fwrite(b, 1, 4, f);
    }
    static void chunk(std::FILE* f, const char (&type)[5],
                      std::span<const std::uint8_t> data) noexcept {
        put32(f, static_cast<std::uint32_t>(data.size()));
        std::fwrite(type, 1, 4, f);
        if (!data.empty()) std::fwrite(data.data(), 1, data.size(), f);
        // CRC over type + data
        std::vector<std::uint8_t> buf;
        buf.reserve(4 + data.size());
        for (int i = 0; i < 4; ++i) buf.push_back(static_cast<std::uint8_t>(type[i]));
        buf.insert(buf.end(), data.begin(), data.end());
        put32(f, det::Crc32::compute(buf));
    }

    static bool write_rgb_stream(std::FILE* f, std::uint32_t w, std::uint32_t h,
                                 std::span<const std::uint32_t> pixels) noexcept {
        if (pixels.size() < std::size_t(w) * h) return false;

        // ---- signature ----
        static const std::uint8_t SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
        std::fwrite(SIG, 1, 8, f);

        // ---- IHDR ----
        std::array<std::uint8_t, 13> ihdr{};
        ihdr[0] = std::uint8_t(w >> 24); ihdr[1] = std::uint8_t(w >> 16);
        ihdr[2] = std::uint8_t(w >> 8);  ihdr[3] = std::uint8_t(w);
        ihdr[4] = std::uint8_t(h >> 24); ihdr[5] = std::uint8_t(h >> 16);
        ihdr[6] = std::uint8_t(h >> 8);  ihdr[7] = std::uint8_t(h);
        ihdr[8]  = 8;    // bit depth
        ihdr[9]  = 2;    // color type: truecolor RGB
        ihdr[10] = 0;    // compression: deflate
        ihdr[11] = 0;    // filter: adaptive
        ihdr[12] = 0;    // interlace: none
        chunk(f, "IHDR", ihdr);

        // ---- raw scanlines: [filter_byte][R G B] x w ----
        const std::size_t raw_len = std::size_t(h) * (1 + std::size_t(w) * 3);
        std::vector<std::uint8_t> raw(raw_len);
        std::size_t o = 0;
        for (std::uint32_t y = 0; y < h; ++y) {
            raw[o++] = 0;                                   // filter type 0
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t p = pixels[std::size_t(y) * w + x];
                raw[o++] = std::uint8_t(p >> 16);
                raw[o++] = std::uint8_t(p >> 8);
                raw[o++] = std::uint8_t(p);
            }
        }

        // ---- IDAT (deflate) ----
        std::vector<std::uint8_t> idat = deflate(raw);
        chunk(f, "IDAT", idat);

        // ---- IEND ----
        static const std::array<std::uint8_t, 0> empty{};
        chunk(f, "IEND", std::span<const std::uint8_t>(empty));

        return true;
    }

    static std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> raw) noexcept {
#ifdef SUMUX_HAVE_ZLIB
        // compress2 emits a complete zlib stream (0x78 header + deflate +
        // adler32) — exactly what the PNG IDAT chunk expects.
        uLongf out_len = compressBound(static_cast<uLong>(raw.size()));
        std::vector<std::uint8_t> out(out_len);
        compress2(out.data(), &out_len, raw.data(),
                  static_cast<uLong>(raw.size()), 6);
        out.resize(out_len);
        return out;
#else
        // stored blocks, max 65535 bytes each
        std::vector<std::uint8_t> out;
        out.push_back(0x78); out.push_back(0x01);            // zlib header
        std::size_t i = 0;
        if (raw.empty()) { out.push_back(0x01); }             // final empty block
        while (i < raw.size()) {
            const std::size_t n = std::min<std::size_t>(raw.size() - i, 65535);
            const bool final_block = (i + n == raw.size());
            out.push_back(final_block ? 0x01 : 0x00);
            out.push_back(std::uint8_t(n & 0xFF));
            out.push_back(std::uint8_t(n >> 8));
            out.push_back(std::uint8_t((~n) & 0xFF));
            out.push_back(std::uint8_t(((~n) >> 8) & 0xFF));
            out.insert(out.end(), raw.begin() + long(i), raw.begin() + long(i + n));
            i += n;
        }
        std::uint32_t a = 1, b = 0;
        for (const std::uint8_t x : raw) { a = (a + x) % 65521; b = (b + a) % 65521; }
        const std::uint32_t adler = (b << 16) | a;
        out.push_back(std::uint8_t(adler >> 24));
        out.push_back(std::uint8_t(adler >> 16));
        out.push_back(std::uint8_t(adler >> 8));
        out.push_back(std::uint8_t(adler));
        return out;
#endif
    }
};

} // namespace sumux::gfx
