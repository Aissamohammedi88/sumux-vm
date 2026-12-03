// ============================================================================
//  SUMUX 1.0 — photon_program.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  The guest firmware: assembled at runtime by the built-in assembler,
//  executed by the PX32 CPU. Per iteration the firmware emits TWO photons:
//    stream A — uniform field scatter (sparse halo)
//    stream B — triangular cluster around screen centre (dense core)
//  Each photon paints a 3-pixel glint (centre, right, below) so the host
//  bloom has energy to spread. Then it prints a UART banner and halts.
// ============================================================================
#pragma once

#include "px32.hpp"

namespace sumux::vm {

struct PhotonProgram {
    Assembler as;
    std::vector<std::uint32_t> code;
    std::uint32_t palette_addr = 0x1000;
    std::uint32_t message_addr = 0x2000;
    std::string message =
        "SUMUX PHOTON FIELD ONLINE :: 3840x2160 :: Aissa Mohammedi, Creator\n";

    // Register map:
    //  x1 lcg state    x2 iterations left   x3 = W     x4 = H
    //  x10 palette base
    //  x5 shift/temp   x6 shift result
    //  x7 px  x8 py    x9 linear index      x12 neighbour idx
    //  x11 palette slot   x13 colour
    //  x14 cx  x15 u2  x16 cy  x17 v2
    //  x20..x21 uart cursor/char
    void build(std::uint32_t W, std::uint32_t H, std::uint32_t iterations,
               std::uint32_t seed) {
        using O = Op;
        auto opn = [](O o) { return static_cast<std::uint8_t>(o); };
        auto S = [&](std::uint8_t rd, std::uint8_t rs, std::uint32_t amt) {
            as.li(5, amt); as.r(opn(O::SRL), rd, rs, 5); };

        as.li(1, seed);
        as.li(2, iterations);
        as.li(3, W);
        as.li(4, H);
        as.li(10, palette_addr);

        as.label("photon_loop");
        // --- LCG advance: x1 = x1 * 1664525 + 1013904223 (wrapping) ---
        as.li(5, 1664525);
        as.r(opn(O::MUL), 1, 1, 5);
        as.li(5, 1013904223);
        as.r(opn(O::ADD), 1, 1, 5);

        // --- emit the sparse field only on even states (halves noise) ---
        as.li(5, 1);
        as.r(opn(O::AND), 18, 1, 5);
        as.branch(opn(O::BEQ), 18, 0, "skipA");

        // ---------------- stream A: uniform photon ----------------
        S(6, 1, 17);
        as.r(opn(O::REM), 7, 6, 3);                 // px
        S(6, 1, 3);
        as.r(opn(O::REM), 8, 6, 4);                 // py
        as.r(opn(O::MUL), 9, 8, 3);
        as.r(opn(O::ADD), 9, 9, 7);                 // idx = py*W + px
        S(6, 1, 13);
        as.li(5, 1);                                // field: cold palette only
        as.r(opn(O::AND), 11, 6, 5);
        as.r(opn(O::ADD), 11, 11, 10);
        as.i(opn(O::LD), 13, 11, 0);                // colour A
        as.r(opn(O::PIX), 0, 9, 13);
        as.li(5, 1);                                // right neighbour
        as.r(opn(O::ADD), 12, 9, 5);
        as.r(opn(O::PIX), 0, 12, 13);
        as.r(opn(O::ADD), 12, 9, 3);                // below neighbour
        as.r(opn(O::PIX), 0, 12, 13);
        as.label("skipA");

        // ---------------- stream B: triangular cluster photon ----------------
        S(6, 1, 12);
        as.r(opn(O::REM), 14, 6, 3);                // u1
        S(6, 1, 5);
        as.r(opn(O::REM), 15, 6, 3);                // u2
        as.r(opn(O::ADD), 14, 14, 15);
        as.li(5, 1);
        as.r(opn(O::SRL), 14, 14, 5);               // cx = (u1+u2)/2
        S(6, 1, 9);
        as.r(opn(O::REM), 16, 6, 4);                // v1
        S(6, 1, 2);
        as.r(opn(O::REM), 17, 6, 4);                // v2
        as.r(opn(O::ADD), 16, 16, 17);
        as.r(opn(O::SRL), 16, 16, 5);               // cy = (v1+v2)/2
        as.r(opn(O::MUL), 9, 16, 3);
        as.r(opn(O::ADD), 9, 9, 14);                // idx
        S(6, 1, 15);
        as.li(5, 3);
        as.r(opn(O::AND), 11, 6, 5);
        as.r(opn(O::ADD), 11, 11, 10);
        as.i(opn(O::LD), 13, 11, 0);                // colour B
        as.r(opn(O::PIX), 0, 9, 13);
        as.li(5, 1);
        as.r(opn(O::ADD), 12, 9, 5);
        as.r(opn(O::PIX), 0, 12, 13);
        as.r(opn(O::ADD), 12, 9, 3);
        as.r(opn(O::PIX), 0, 12, 13);

        // ---------------- loop control ----------------
        as.li(5, 1);
        as.r(opn(O::SUB), 2, 2, 5);
        as.branch(opn(O::BNE), 2, 0, "photon_loop");

        // ---------------- UART banner ----------------
        as.li(20, message_addr);
        as.label("uart_loop");
        as.i(opn(O::LD), 21, 20, 0);
        as.branch(opn(O::BEQ), 21, 0, "uart_done");
        as.r(opn(O::UART), 0, 21, 21);
        as.li(5, 4);
        as.r(opn(O::ADD), 20, 20, 5);
        as.branch(opn(O::BNE), 21, 0, "uart_loop");
        as.label("uart_done");

        // ---------------- checksum + halt ----------------
        as.i(opn(O::SYS), 31, 0, 1);                // x31 = CRC32(ram)
        as.i(opn(O::SYS), 0, 0, 0);                 // HALT

        as.link();
        code = as.code;
    }

    [[nodiscard]] std::array<std::uint32_t, 4> palette() const noexcept {
        // photonic emission lines: cyan / violet / orange / white-hot
        return {0x00E5FFu, 0x6A00FFu, 0xFF7B00u, 0xD6F0FFu};
    }
};

} // namespace sumux::vm
