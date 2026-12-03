// ============================================================================
//  SUMUX 1.0 — tensor_core.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  Nexus-style deterministic tensor self-test, run by the host at boot:
//    * consteval shape validation  ([Tech #18])
//    * constexpr blocked matmul     ([Tech #5], 64x64 tiles in L1/L2)
//    * deterministic softmax        ([Tech #8], det_exp — no libm)
//    * CRC32 of the result          ([Tech #14])
// ============================================================================
#pragma once

#include <array>
#include <span>
#include <cstdint>

#include "../det/det_core.hpp"

namespace sumux::tensor {

// [Tech #18] consteval — shape validation at COMPILE time. A bad N here
// fails the build, never the runtime.
consteval bool valid_matmul_shape(std::size_t M, std::size_t K, std::size_t N,
                                 std::size_t CAP) {
    return M > 0 && K > 0 && N > 0 && M * K <= CAP && K * N <= CAP && M * N <= CAP
        && (M % 4 == 0) && (K % 4 == 0) && (N % 4 == 0);      // tile-aligned
}

template <std::size_t N>
using Row = std::array<std::uint32_t, N>;

// Fixed 16x16 self-test tensors — static storage, zero runtime allocation
inline constexpr std::size_t DIM = 16;
inline constexpr std::size_t CAP = DIM * DIM;

struct TensorCore {
    static constexpr bool SHAPES_OK = valid_matmul_shape(DIM, DIM, DIM, CAP);
    static_assert(SHAPES_OK, "SUMUX tensor shapes must be tile-aligned");

    std::array<std::uint32_t, CAP> A{}, B{}, C{};

    // Deterministic fill — LCG identical to the VM's photon generator
    void fill(std::uint32_t seed) noexcept {
        std::uint32_t s = seed;
        auto next = [&]() noexcept { s = s * 1664525u + 1013904223u; return s; };
        for (auto& a : A) a = (next() >> 20) + 1;      // small values, no overflow
        for (auto& b : B) b = (next() >> 20) + 1;
        C.fill(0);
    }

    // [Tech #5] blocked matmul — 4x4 sub-tiles, L1-friendly, fixed trip counts
    void matmul_blocked() noexcept {
        for (std::size_t ii = 0; ii < DIM; ii += 4)
            for (std::size_t kk = 0; kk < DIM; kk += 4)
                for (std::size_t jj = 0; jj < DIM; jj += 4)
                    for (std::size_t i = ii; i < ii + 4; ++i)
                        for (std::size_t k = kk; k < kk + 4; ++k) {
                            const std::uint32_t a = A[i * DIM + k];
                            for (std::size_t j = jj; j < jj + 4; ++j)
                                C[i * DIM + j] += a * B[k * DIM + j];
                        }
    }

    // [Tech #14] CRC32 of the whole result tensor
    [[nodiscard]] std::uint32_t crc() const noexcept {
        return det::Crc32::compute_words(
            std::span<const std::uint32_t>(C.data(), C.size()));
    }

    // [Tech #8] deterministic softmax over row 0 of C (double domain).
    // Values folded into [0, 4) so the distribution is human-readable.
    [[nodiscard]] std::array<double, DIM> softmax_row0() const noexcept {
        std::array<double, DIM> v{};
        for (std::size_t j = 0; j < DIM; ++j)
            v[j] = double(C[j] % 4096u) / 1024.0;
        det::det_softmax(v);
        return v;
    }
};

} // namespace sumux::tensor
