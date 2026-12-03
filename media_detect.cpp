// ============================================================================
//  SUMUX 1.0 — media_detect.cpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
// ============================================================================
#include "media_detect.hpp"

#include <cstring>
#include <cstdio>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace sumux::storage {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// ZIP — find EOCD from the tail, then walk the central directory
// ---------------------------------------------------------------------------
std::optional<DetectedMedia> parse_zip(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;

    f.seekg(0, std::ios::end);
    const std::streamsize size = f.tellg();
    if (size < 22) return std::nullopt;

    // EOCD lives in the last 64 KiB (comment can be up to 65535 bytes)
    const std::streamsize tail = size > 66000 ? 66000 : size;
    std::vector<char> buf(static_cast<std::size_t>(tail));
    f.seekg(size - tail, std::ios::beg);
    f.read(buf.data(), tail);

    std::size_t eocd = 0;
    bool found = false;
    for (std::size_t i = buf.size(); i >= 22; --i) {
        const std::size_t off = i - 22;
        if (std::memcmp(buf.data() + off, "PK\x05\x06", 4) == 0) {
            eocd = off; found = true; break;
        }
        if (buf.size() - i > 65558) break;               // comment limit
    }
    if (!found) return std::nullopt;

    const auto u16 = [&](std::size_t p) {
        return std::uint16_t(std::uint8_t(buf[p]) | (std::uint16_t(std::uint8_t(buf[p + 1])) << 8)); };
    const auto u32 = [&](std::size_t p) {
        return std::uint32_t(std::uint8_t(buf[p]) | (std::uint32_t(std::uint8_t(buf[p + 1])) << 8)
            | (std::uint32_t(std::uint8_t(buf[p + 2])) << 16)
            | (std::uint32_t(std::uint8_t(buf[p + 3])) << 24)); };

    const std::uint16_t entries = u16(eocd + 10);
    const std::uint32_t cd_off  = u32(eocd + 16);

    DetectedMedia m;
    m.kind = DetectedMedia::Kind::ZIP;
    m.path = path;

    f.clear();
    f.seekg(cd_off, std::ios::beg);
    std::vector<char> cd(entries ? 46 * std::size_t(entries) : 46);
    if (entries) {
        f.read(cd.data(), std::streamsize(cd.size()));
        std::size_t p = 0;
        for (std::uint16_t i = 0; i < entries && p + 46 <= cd.size(); ++i) {
            if (std::memcmp(cd.data() + p, "PK\x01\x02", 4) != 0) break;
            const std::uint16_t name_len = std::uint16_t(std::uint8_t(cd[p + 28]))
                                          | (std::uint16_t(std::uint8_t(cd[p + 29])) << 8);
            const std::uint16_t extra_len = std::uint16_t(std::uint8_t(cd[p + 30]))
                                           | (std::uint16_t(std::uint8_t(cd[p + 31])) << 8);
            const std::uint16_t comment_len = std::uint16_t(std::uint8_t(cd[p + 32]))
                                              | (std::uint16_t(std::uint8_t(cd[p + 33])) << 8);
            ZipEntry e;
            e.name.assign(cd.data() + p + 46, name_len);
            e.compressed_size = std::uint32_t(std::uint8_t(cd[p + 20]))
                              | (std::uint32_t(std::uint8_t(cd[p + 21])) << 8)
                              | (std::uint32_t(std::uint8_t(cd[p + 22])) << 16)
                              | (std::uint32_t(std::uint8_t(cd[p + 23])) << 24);
            e.uncompressed_size = std::uint32_t(std::uint8_t(cd[p + 24]))
                                | (std::uint32_t(std::uint8_t(cd[p + 25])) << 8)
                                | (std::uint32_t(std::uint8_t(cd[p + 26])) << 16)
                                | (std::uint32_t(std::uint8_t(cd[p + 27])) << 24);
            e.crc32 = std::uint32_t(std::uint8_t(cd[p + 16]))
                    | (std::uint32_t(std::uint8_t(cd[p + 17])) << 8)
                    | (std::uint32_t(std::uint8_t(cd[p + 18])) << 16)
                    | (std::uint32_t(std::uint8_t(cd[p + 19])) << 24);
            m.entries.push_back(std::move(e));
            p += 46 + name_len + extra_len + comment_len;
        }
    }
    for (const auto& e : m.entries) m.total_uncompressed += e.uncompressed_size;
    return m;
}

// ---------------------------------------------------------------------------
// ISO-9660 — volume descriptor at sector 16 (0x8000)
// ---------------------------------------------------------------------------
std::optional<DetectedMedia> parse_iso(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    f.seekg(0x8000, std::ios::beg);                       // sector 16 * 2048
    char hdr[8] = {};
    f.read(hdr, 8);
    if (f.gcount() < 8) return std::nullopt;
    // magic: [type=1]['C']['D']['0']['0']['1'][version]
    if (std::memcmp(hdr, "\x01" "CD001", 6) != 0) return std::nullopt;

    DetectedMedia m;
    m.kind = DetectedMedia::Kind::ISO;
    m.path = path;
    char label[33] = {};
    f.seekg(0x8028, std::ios::beg);                        // volume id field
    f.read(label, 32);
    for (int i = 31; i >= 0 && label[i] == ' '; --i) label[i] = 0;
    m.volume_label = label;
    return m;
}

std::optional<DetectedMedia> detect_file(const std::string& path) noexcept {
    const auto lower = [&] {
        std::string s = path;
        for (char& c : s) c = char(tolower(static_cast<unsigned char>(c)));
        return s; }();
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".zip") == 0) {
        if (auto m = parse_zip(path)) return m;
    }
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".iso") == 0) {
        if (auto m = parse_iso(path)) return m;
    }
    // content sniffing fallback for extensionless files
    if (auto m = parse_zip(path)) return m;
    if (auto m = parse_iso(path)) return m;
    return std::nullopt;
}

std::vector<DetectedMedia> scan_directory(const std::string& dir) noexcept {
    std::vector<DetectedMedia> found;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        if (auto m = detect_file(entry.path().string()))
            found.push_back(std::move(*m));
    }
    return found;
}

} // namespace sumux::storage
