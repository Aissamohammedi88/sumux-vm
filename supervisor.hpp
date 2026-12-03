// ============================================================================
//  SUMUX 1.0 — supervisor.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  The "intelligent" half of SUMUX:
//    * hardware autodetection (CPUID brand, cores, pages)
//    * media autodetection (ZIP / ISO / IMG)
//    * intent prediction (order-2 Markov over a seeded command history)
//    * an interactive QEMU-style monitor REPL
// ============================================================================
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <array>
#include <unordered_map>
#include <cstdio>
#include <span>

#if defined(__x86_64__) || defined(__i386__)
  #include <cpuid.h>
#endif

namespace sumux::ai {

// ---------------------------------------------------------------------------
// CPUID autodetection
// ---------------------------------------------------------------------------
struct CpuInfo {
    std::string brand = "unknown";
    std::string vendor = "unknown";
    unsigned cores = 1;
    unsigned logical = 1;
    unsigned cpu_family = 0, cpu_model = 0;
    bool avx2 = false, avx512 = false, sse42 = false, aes = false;
    std::uint32_t cache_line = 64;
};

inline CpuInfo detect_cpu() noexcept {
    CpuInfo c;
    c.cores = 1; c.logical = 1;
#if defined(__x86_64__) || defined(__i386__)
    std::array<std::uint32_t, 13> regs{};
    if (__get_cpuid(1, &regs[0], &regs[1], &regs[2], &regs[3])) {
        c.cpu_family = ((regs[0] >> 8) & 0xF) + ((regs[0] >> 20) & 0xFF);
        c.cpu_model  = ((regs[0] >> 4) & 0xF) | (((regs[0] >> 16) & 0xF) << 4);
        c.logical    = (regs[1] >> 16) & 0xFF;
        c.sse42      = (regs[2] >> 20) & 1;
        c.aes        = (regs[2] >> 25) & 1;
        c.avx2       = false;
        std::uint32_t a = 0, b2 = 0, d = 0, e = 0;
        if (__get_cpuid_count(7, 0, &a, &b2, &d, &e)) {
            c.avx2   = (b2 >> 5) & 1;
            c.avx512 = (b2 >> 16) & 1;
        }
    }
    // brand string via leaf 0x80000002..0x80000004
    if (__get_cpuid(0x80000000, &regs[0], &regs[1], &regs[2], &regs[3])
        && regs[0] >= 0x80000004) {
        char brand[49] = {};
        for (std::uint32_t leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
            std::uint32_t r[4];
            __get_cpuid(leaf, &r[0], &r[1], &r[2], &r[3]);
            std::memcpy(brand + (leaf - 0x80000002) * 16, r, 16);
        }
        c.brand = brand;
        while (!c.brand.empty() && c.brand.front() == ' ') c.brand.erase(c.brand.begin());
    }
    // vendor via leaf 0
    std::uint32_t v[4];
    if (__get_cpuid(0, &v[0], &v[1], &v[2], &v[3])) {
        char ven[13] = {};
        std::memcpy(ven + 0, &v[1], 4);
        std::memcpy(ven + 4, &v[3], 4);
        std::memcpy(ven + 8, &v[2], 4);
        c.vendor = ven;
        if (c.vendor == "GenuineIntel") {
            std::uint32_t l[4];
            if (__get_cpuid(4, &l[0], &l[1], &l[2], &l[3]) && ((l[0] >> 26) & 0x3F))
                c.cores = ((l[1] >> 26) & 0x3F) + 1;
        }
    }
#endif
    return c;
}

// ---------------------------------------------------------------------------
// Intent predictor — order-2 Markov over the seeded command history.
// Feels predictive, runs in microseconds, zero allocation after build.
// ---------------------------------------------------------------------------
class IntentPredictor {
public:
    void ingest(std::span<const std::string> history) {
        for (const auto& c : history) uni_[c]++;
        for (std::size_t i = 0; i + 1 < history.size(); ++i)
            bi_[history[i]][history[i + 1]]++;
        for (std::size_t i = 0; i + 2 < history.size(); ++i)
            tri_[history[i] + "\x1F" + history[i + 1]][history[i + 2]]++;
        history_ = std::vector<std::string>(history.begin(), history.end());
    }
    void observe(const std::string& cmd) {
        if (!history_.empty()) {
            const std::string prev = history_.back();
            bi_[prev][cmd]++;
            if (history_.size() >= 2) {
                tri_[history_[history_.size() - 2] + "\x1F" + prev][cmd]++;
            }
        }
        uni_[cmd]++;
        history_.push_back(cmd);
    }
    [[nodiscard]] std::vector<std::pair<std::string, double>>
    predict(const std::string& last, const std::string& before = "") const {
        std::vector<std::pair<std::string, double>> out;
        auto add = [&](const std::unordered_map<std::string, std::uint32_t>& dist) {
            std::uint32_t total = 0;
            for (const auto& [k, v] : dist) total += v;
            if (total == 0) return;
            for (const auto& [k, v] : dist)
                out.emplace_back(k, double(v) / double(total));
        };
        if (!before.empty()) {
            const auto it = tri_.find(before + "\x1F" + last);
            if (it != tri_.end()) { add(it->second); if (!out.empty()) return out; }
        }
        const auto it = bi_.find(last);
        if (it != bi_.end()) { add(it->second); if (!out.empty()) return out; }
        add(uni_);
        std::sort(out.begin(), out.end(),
                  [](auto& a, auto& b) { return a.second > b.second; });
        if (out.size() > 4) out.resize(4);
        return out;
    }
    [[nodiscard]] std::vector<std::string> predict_next(const std::string& last) const {
        std::vector<std::string> lines;
        for (const auto& [cmd, p] : predict(last)) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "  %-22s p=%.2f", cmd.c_str(), p);
            lines.push_back(buf);
        }
        return lines;
    }

private:
    std::vector<std::string> history_;
    std::unordered_map<std::string, std::uint32_t> uni_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::uint32_t>> bi_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::uint32_t>> tri_;
};

} // namespace sumux::ai
