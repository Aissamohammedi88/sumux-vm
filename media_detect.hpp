// ============================================================================
//  SUMUX 1.0 — media_detect.hpp / .cpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  Storage autodetection: scans a directory (or explicit path) for
//  .zip / .iso / .img media, parses their structures and exposes a
//  virtual block-device catalog the VM can "boot" from.
//
//    ZIP  : End-of-Central-Directory (EOCD, sig 0x06054B50) + central
//           directory entries (sig 0x02014B50)
//    ISO  : ISO-9660 volume descriptor at sector 16 ("CD001" magic)
// ============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <optional>

namespace sumux::storage {

struct ZipEntry {
    std::string name;
    std::uint32_t compressed_size = 0;
    std::uint32_t uncompressed_size = 0;
    std::uint32_t crc32 = 0;
};

struct DetectedMedia {
    enum class Kind : std::uint8_t { ZIP, ISO, IMG, UNKNOWN };
    Kind kind = Kind::UNKNOWN;
    std::string path;
    std::string kind_name() const {
        switch (kind) {
        case Kind::ZIP: return "ZIP archive";
        case Kind::ISO: return "ISO-9660 image";
        case Kind::IMG: return "raw disk image";
        default:        return "unknown";
        }
    }
    // ZIP payload
    std::vector<ZipEntry> entries;
    std::uint64_t total_uncompressed = 0;

    // ISO payload
    std::string volume_label;

    [[nodiscard]] bool is_bootable() const {                    // heuristic
        if (kind == Kind::ISO) return true;
        if (kind != Kind::ZIP) return false;
        for (const auto& e : entries) {
            const auto n = e.name;
            const auto ends = [&](const char* s) {
                const std::size_t L = std::strlen(s);
                return n.size() >= L && n.compare(n.size() - L, L, s) == 0; };
            if (ends(".img") || ends(".vmdk") || ends(".iso") ||
                ends("vmlinuz") || ends(".elf") || ends(".bin"))
                return true;
        }
        return false;
    }
};

// Parse a .zip — reads EOCD + central directory
std::optional<DetectedMedia> parse_zip(const std::string& path) noexcept;

// Parse an .iso — checks ISO-9660 magic at sector 16
std::optional<DetectedMedia> parse_iso(const std::string& path) noexcept;

// Detect a single file by extension + magic sniffing
std::optional<DetectedMedia> detect_file(const std::string& path) noexcept;

// Scan a directory for all supported media
std::vector<DetectedMedia> scan_directory(const std::string& dir) noexcept;

} // namespace sumux::storage
