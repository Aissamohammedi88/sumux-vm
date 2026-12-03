// ============================================================================
//  SUMUX 1.0 — px32.hpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  PX32 — the "Photon ISA": a 32-bit fixed-width virtual instruction set.
//  Architecture inspired by the classic Machine/CPU/MemoryRegion split of
//  QEMU, implemented from scratch — zero lines of QEMU source (GPL-clean).
//
//  Encoding (one 32-bit word per instruction), formats chosen by opcode:
//    R : [ op:6 | rd:5  | rs1:5 | rs2:5 | spare:11 ]      arithmetic, pix, uart
//    I : [ op:6 | rd:5  | rs1:5 | imm:16          ]      addi, lui, ld, sys
//    S : [ op:6 | spare | rs1:5 | rs2:5 | imm:16  ]      st (rd slot unused)
//    B : [ op:6 | spare | rs1:5 | rs2:5 | off:11s ]      branches (offset x4)
//
//  Memory map:
//      0x0000_0000 .. 0x0000_FFFF   RAM      (64 KiB, fixed pool)
//      0x4000_0000                   UART     (MMIO -> console)
//      0x5000_0000                   PHOTON   (MMIO -> 4K framebuffer)
// ============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <array>
#include <vector>
#include <unordered_map>
#include <string>

#include "../det/det_core.hpp"

namespace sumux::vm {

// ---------------------------------------------------------------------------
// ISA — opcode list + constexpr metadata table
// ---------------------------------------------------------------------------
enum class Op : std::uint8_t {
    NOP  = 0,
    ADD  = 1,   // R: rd = rs1 + rs2
    SUB  = 2,   // R: rd = rs1 - rs2
    MUL  = 3,   // R: rd = rs1 * rs2   (wrapping 32-bit)
    DIV  = 4,   // R: rd = rs1 / rs2   (guarded: /0 -> 0)
    REM  = 5,   // R: rd = rs1 % rs2   (guarded: %0 -> 0)
    AND  = 6,   // R
    OR   = 7,   // R
    XOR  = 8,   // R
    SLL  = 9,   // R: rd = rs1 << (rs2 & 31)
    SRL  = 10,  // R: rd = rs1 >> (rs2 & 31)  logical
    ADDI = 11,  // I: rd = rs1 + sext(imm16)
    LUI  = 12,  // I: rd = zext(imm16) << 16
    LD   = 13,  // I: rd = mem32[rs1 + sext(imm16)]
    ST   = 14,  // S: mem32[rs1 + sext(imm16)] = rs2
    BEQ  = 15,  // B: if rs1 == rs2 pc += off11 * 4
    BNE  = 16,  // B: if rs1 != rs2 pc += off11 * 4
    BLT  = 17,  // B: signed <
    BGE  = 18,  // B: signed >=
    JAL  = 19,  // B: rd = pc+4 ; pc += off11 * 4
    PIX  = 20,  // R: fb_pixel[rs1 % PIXELS] = rs2   (0xRRGGBB)  <- photonic MMIO
    UART = 21,  // R: console.putc(rs2 & 0xFF)
    SYS  = 22,  // I: imm selects service: 0 = HALT, 1 = CRC32(ram) -> rd
    HALT = 23,
    __COUNT
};

struct OpInfo { const char* mnemonic; char format; const char* doc; };
inline constexpr std::array<OpInfo, static_cast<std::size_t>(Op::__COUNT)> ISA_TABLE{{
    {"nop",  'R', "no operation"},
    {"add",  'R', "rd = rs1 + rs2"},
    {"sub",  'R', "rd = rs1 - rs2"},
    {"mul",  'R', "rd = rs1 * rs2 (wrapping)"},
    {"div",  'R', "rd = rs1 / rs2 (guarded /0)"},
    {"rem",  'R', "rd = rs1 % rs2 (guarded %0)"},
    {"and",  'R', "bitwise and"},
    {"or",   'R', "bitwise or"},
    {"xor",  'R', "bitwise xor"},
    {"sll",  'R', "shift left logical"},
    {"srl",  'R', "shift right logical"},
    {"addi", 'I', "rd = rs1 + sext(imm16)"},
    {"lui",  'I', "rd = imm16 << 16"},
    {"ld",   'I', "load word  rs1+imm16"},
    {"st",   'S', "store word rs1+imm16 = rs2"},
    {"beq",  'B', "branch if equal      (off x4)"},
    {"bne",  'B', "branch if not equal  (off x4)"},
    {"blt",  'B', "branch if less than  (off x4)"},
    {"bge",  'B', "branch if >=          (off x4)"},
    {"jal",  'B', "jump and link        (off x4)"},
    {"pix",  'R', "photon write: fb[rs1]=rs2"},
    {"uart", 'R', "console write rs2"},
    {"sys",  'I', "service imm: 0 halt, 1 crc32"},
    {"halt", 'R', "stop the machine"},
}};

// Encoding helpers — each returns one packed 32-bit word
[[nodiscard]] constexpr std::uint32_t enc_r(std::uint8_t op, std::uint8_t rd,
                                            std::uint8_t rs1, std::uint8_t rs2) noexcept {
    return (std::uint32_t{op} << 26) | (static_cast<std::uint32_t>(rd & 31u) << 21)
         | (static_cast<std::uint32_t>(rs1 & 31u) << 16) | (static_cast<std::uint32_t>(rs2 & 31u) << 11);
}
[[nodiscard]] constexpr std::uint32_t enc_i(std::uint8_t op, std::uint8_t rd,
                                            std::uint8_t rs1, std::uint16_t imm) noexcept {
    return (std::uint32_t{op} << 26) | (static_cast<std::uint32_t>(rd & 31u) << 21)
         | (static_cast<std::uint32_t>(rs1 & 31u) << 16) | std::uint32_t{imm};
}
[[nodiscard]] constexpr std::uint32_t enc_s(std::uint8_t op, std::uint8_t rs1,
                                            std::uint8_t rs2, std::uint16_t imm) noexcept {
    return (std::uint32_t{op} << 26) | (static_cast<std::uint32_t>(rs1 & 31u) << 16)
         | (static_cast<std::uint32_t>(rs2 & 31u) << 11) | std::uint32_t{imm};
}
[[nodiscard]] constexpr std::uint32_t enc_b(std::uint8_t op, std::uint8_t rs1,
                                            std::uint8_t rs2, std::int16_t off) noexcept {
    return (std::uint32_t{op} << 26) | (static_cast<std::uint32_t>(rs1 & 31u) << 16)
         | (static_cast<std::uint32_t>(rs2 & 31u) << 11) | (std::uint32_t(static_cast<std::uint16_t>(off)) & 0x7FFu);
}

// ---------------------------------------------------------------------------
// MMIO devices
// ---------------------------------------------------------------------------
struct PhotonDevice {
    std::uint32_t* pixels = nullptr;      // linear RGB888 packed (0xRRGGBB)
    std::size_t   pixel_count = 0;
    std::uint64_t writes = 0;             // instrumentation
};

struct UartDevice {
    std::string out;
    void putc(std::uint8_t c) noexcept { out.push_back(static_cast<char>(c)); }
};

// ---------------------------------------------------------------------------
// CpuCore — the PX32 interpreter. Every path noexcept ([Tech #10]).
// ---------------------------------------------------------------------------
class CpuCore {
public:
    static constexpr std::size_t  RAM_BYTES = 64 * 1024;
    static constexpr std::size_t  RAM_WORDS = RAM_BYTES / 4;

    det::FixedPool<RAM_BYTES> ram{};
    std::array<std::uint32_t, 32> regs{};
    std::uint32_t pc = 0;
    std::uint64_t cycles = 0, retired = 0;
    bool halted = false;

    PhotonDevice* photon = nullptr;
    UartDevice*  uart = nullptr;

    void attach(PhotonDevice& p, UartDevice& u) noexcept { photon = &p; uart = &u; }

    void load_program(std::span<const std::uint32_t> code) noexcept {
        std::memcpy(ram.bytes.data(), code.data(), code.size_bytes());
    }
    void poke_word(std::uint32_t addr, std::uint32_t v) noexcept {
        if (addr + 4 <= RAM_BYTES) std::memcpy(ram.bytes.data() + addr, &v, 4);
    }

    // [Tech #20] full RAM snapshot before execution — replayable, diffable
    [[nodiscard]] std::array<std::uint8_t, RAM_BYTES> snapshot() const noexcept { return ram.bytes; }
    void restore(const std::array<std::uint8_t, RAM_BYTES>& img) noexcept {
        std::memcpy(ram.bytes.data(), img.data(), RAM_BYTES);
    }

    void run(std::uint64_t max_cycles) noexcept {
        while (!halted && cycles < max_cycles) step();
    }

    void step() noexcept {
        const std::uint32_t instr = read32(pc);
        const std::uint8_t op  = static_cast<std::uint8_t>(instr >> 26);
        const std::uint8_t rd  = static_cast<std::uint8_t>((instr >> 21) & 31);
        const std::uint8_t rs1 = static_cast<std::uint8_t>((instr >> 16) & 31);
        const std::uint8_t rs2 = static_cast<std::uint8_t>((instr >> 11) & 31);
        const std::uint16_t imm16 = static_cast<std::uint16_t>(instr & 0xFFFF);
        const std::int16_t  off11 = static_cast<std::int16_t>(
            static_cast<std::int16_t>(instr & 0x7FF) << 5) >> 5;   // sign-extend 11 bits

        const std::uint32_t a = rs1 ? regs[rs1] : 0;
        const std::uint32_t b = rs2 ? regs[rs2] : 0;
        std::uint32_t next_pc = pc + 4;
        std::uint32_t result = 0;
        bool write_rd = true;

        switch (static_cast<Op>(op)) {
        case Op::NOP:  break;
        case Op::ADD:  result = a + b; break;
        case Op::SUB:  result = a - b; break;
        case Op::MUL:  result = a * b; break;
        case Op::DIV:  result = (b == 0) ? 0u : (a / b); break;
        case Op::REM:  result = (b == 0) ? 0u : (a % b); break;
        case Op::AND:  result = a & b; break;
        case Op::OR:   result = a | b; break;
        case Op::XOR:  result = a ^ b; break;
        case Op::SLL:  result = a << (b & 31u); break;
        case Op::SRL:  result = a >> (b & 31u); break;
        case Op::ADDI: result = a + static_cast<std::uint32_t>(static_cast<std::int16_t>(imm16)); break;
        case Op::LUI:  result = std::uint32_t{imm16} << 16; break;
        case Op::LD: {
            const std::uint32_t addr = a + static_cast<std::uint32_t>(static_cast<std::int16_t>(imm16));
            result = read32(addr);
            break;
        }
        case Op::ST: {
            const std::uint32_t addr = a + static_cast<std::uint32_t>(static_cast<std::int16_t>(imm16));
            write32(addr, b);
            write_rd = false;
            break;
        }
        case Op::BEQ: if (a == b) { next_pc = pc + static_cast<std::uint32_t>(off11) * 4; } break;
        case Op::BNE: if (a != b) { next_pc = pc + static_cast<std::uint32_t>(off11) * 4; } break;
        case Op::BLT: if (std::int32_t(a) <  std::int32_t(b)) {
                           next_pc = pc + static_cast<std::uint32_t>(off11) * 4; } break;
        case Op::BGE: if (std::int32_t(a) >= std::int32_t(b)) {
                           next_pc = pc + static_cast<std::uint32_t>(off11) * 4; } break;
        case Op::JAL: result = pc + 4; next_pc = pc + static_cast<std::uint32_t>(off11) * 4; break;
        case Op::PIX: {
            if (photon) {
                const std::size_t idx = a % photon->pixel_count;   // a = linear index
                photon->pixels[idx] = b & 0x00FF'FFFFu;
                ++photon->writes;
            }
            write_rd = false;
            break;
        }
        case Op::UART: if (uart) uart->putc(static_cast<std::uint8_t>(b & 0xFF)); write_rd = false; break;
        case Op::SYS: {
            if (imm16 == 0) halted = true;                          // HALT service
            else if (imm16 == 1) result = det::Crc32::compute_words(ram.words()); // CRC service
            break;
        }
        case Op::HALT: halted = true; break;
        default: halted = true; break;                              // unknown -> trap
        }

        if (write_rd && rd != 0) regs[rd] = result;
        pc = next_pc & 0xFFFF'FFFCu;
        ++cycles;
        ++retired;
    }

    void reset() noexcept {
        regs.fill(0);
        pc = 0; cycles = 0; retired = 0; halted = false;
        ram.bytes.fill(0);
    }

private:
    [[nodiscard]] std::uint32_t read32(std::uint32_t addr) const noexcept {
        if (addr + 4 > RAM_BYTES) return 0;
        std::uint32_t v;
        std::memcpy(&v, ram.bytes.data() + addr, 4);
        return v;
    }
    void write32(std::uint32_t addr, std::uint32_t v) noexcept {
        if (addr + 4 > RAM_BYTES) return;
        std::memcpy(ram.bytes.data() + addr, &v, 4);
    }
};

// ---------------------------------------------------------------------------
// Assembler — labels + pseudo-ops, assembles the photon program at runtime
// ---------------------------------------------------------------------------
class Assembler {
public:
    std::vector<std::uint32_t> code;

    // 32-bit constant loader (pseudo): LUI + ADDI with the classic
    // hi-bump algorithm — works for every 32-bit value.
    void li(std::uint8_t rd, std::uint32_t value) {
        std::uint32_t hi = value >> 16;
        std::uint32_t lo = value & 0xFFFFu;
        if (lo >= 0x8000u) { ++hi; lo -= 0x1'0000u; }
        code.push_back(enc_i(static_cast<std::uint8_t>(Op::LUI),  rd, 0,
                            static_cast<std::uint16_t>(hi & 0xFFFF)));
        code.push_back(enc_i(static_cast<std::uint8_t>(Op::ADDI), rd, rd,
                             static_cast<std::uint16_t>(lo & 0xFFFF)));
    }
    void r(std::uint8_t opn, std::uint8_t rd, std::uint8_t rs1, std::uint8_t rs2) {
        code.push_back(enc_r(opn, rd, rs1, rs2));
    }
    void i(std::uint8_t opn, std::uint8_t rd, std::uint8_t rs1, std::uint16_t imm) {
        code.push_back(enc_i(opn, rd, rs1, imm));
    }
    void s(std::uint8_t opn, std::uint8_t rs1, std::uint8_t rs2, std::uint16_t imm) {
        code.push_back(enc_s(opn, rs1, rs2, imm));
    }
    void branch(std::uint8_t opn, std::uint8_t rs1, std::uint8_t rs2,
                const std::string& target) {
        code.push_back(enc_b(opn, rs1, rs2, 0));
        fixups_.push_back({target, code.size() - 1});
    }
    void label(const std::string& name) { labels_[name] = static_cast<std::uint32_t>(code.size()); }

    // Resolve every branch label to an 11-bit instruction offset
    void link() {
        for (const auto& f : fixups_) {
            const auto it = labels_.find(f.label);
            if (it == labels_.end()) continue;
            const std::int64_t delta =
                static_cast<std::int64_t>(it->second) - static_cast<std::int64_t>(f.instr_index);
            const std::int64_t clamped = delta > 1023 ? 1023 : (delta < -1024 ? -1024 : delta);
            code[f.instr_index] = (code[f.instr_index] & ~0x7FFu)
                                | (static_cast<std::uint32_t>(clamped) & 0x7FFu);
        }
        fixups_.clear();
    }

private:
    struct Fixup { std::string label; std::size_t instr_index; };
    std::unordered_map<std::string, std::uint32_t> labels_;
    std::vector<Fixup> fixups_;
};

} // namespace sumux::vm
