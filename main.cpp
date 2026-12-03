// ============================================================================
//  SUMUX 1.0 — Smart Universal Machine (emUlator) — main.cpp
//  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
//
//  Boot flow:
//    1. banner + hardware autodetection        (supervisor)
//    2. media autodetection (ZIP / ISO / IMG)   (storage)
//    3. assemble + load the photon firmware    (vm)
//    4. snapshot RAM, run the VM               (determinism)
//    5. tensor self-test on the host           (tensor_core)
//    6. bloom + tone-map + PNG write (4K)      (gfx)
//    7. CRC32 double-run determinism proof     (det)
//    8. optional interactive monitor           (supervisor)
// ============================================================================
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <cstdlib>
#include <filesystem>

#include "det/det_core.hpp"
#include "vm/px32.hpp"
#include "vm/photon_program.hpp"
#include "vm/tensor_core.hpp"
#include "gfx/framebuffer.hpp"
#include "gfx/png_writer.hpp"
#include "storage/media_detect.hpp"
#include "ai/supervisor.hpp"

using namespace sumux;

namespace {

constexpr std::uint32_t PHOTONS = 24000;
constexpr std::uint32_t SEED    = 0x2F6E2B1u;

[[nodiscard]] std::size_t fb_threads() noexcept {
    return std::max<std::size_t>(std::thread::hardware_concurrency(), 1);
}

// ---------------------------------------------------------------------------
// Interactive QEMU-style monitor — the "intelligent" REPL
// ---------------------------------------------------------------------------
void run_monitor(const vm::PhotonProgram& prog,
                const std::vector<storage::DetectedMedia>& media) {
    static const std::vector<std::string> seed_history = {
        "info", "detect", "boot photon", "predict", "info", "crc",
        "detect", "ask", "boot photon", "predict", "quit"
    };
    ai::IntentPredictor intent;
    intent.ingest(seed_history);
    std::string last = seed_history.back();

    std::puts("\x1B[38;2;255;123;0m[monitor]\x1B[0m interactive — commands: "
              "info isa media predict ask crc quit");
    char line[256];
    for (;;) {
        std::printf("\x1B[38;2;0;229;255m(sumux)\x1B[0m ");
        if (!std::fgets(line, sizeof line, stdin)) break;
        std::string cmd = line;
        while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r')) cmd.pop_back();
        if (cmd == "quit" || cmd == "q") break;
        if (cmd.empty()) continue;

        if (cmd == "info") {
            const auto c = ai::detect_cpu();
            std::printf("  SUMUX 1.0 — PX32 photon-ISA machine\n"
                        "  cpu       : %s\n  isa       : %zu ops\n"
                        "  firmware  : %zu instrs\n  geometry  : %ux%u\n",
                        c.brand.c_str(), vm::ISA_TABLE.size(), prog.code.size(),
                        det::UHD_4K.width, det::UHD_4K.height);
        } else if (cmd == "isa") {
            for (const auto& op : vm::ISA_TABLE)
                std::printf("  %-6s %c  %s\n", op.mnemonic, op.format, op.doc);
        } else if (cmd == "media") {
            if (media.empty()) std::puts("  no media detected");
            for (const auto& m : media)
                std::printf("  %-24s %s (%zu entries)\n",
                            m.path.c_str(), m.kind_name().c_str(), m.entries.size());
        } else if (cmd == "predict") {
            std::puts("  intent predictor (order-2 Markov):");
            for (const auto& l : intent.predict_next(last))
                std::printf("%s\n", l.c_str());
        } else if (cmd == "crc") {
            std::puts("  re-run `sumux` to recompute guest/frame/tensor CRC32");
        } else if (cmd == "ask") {
            std::puts("  ask: route a query to the AI endpoint — configure "
                      ".z-ai-config (see README)");
            std::puts("  offline answer: the photonic core is deterministic; "
                      "the CRC of your run is stable across every machine.");
        } else {
            std::printf("  unknown command: %s\n", cmd.c_str());
        }
        intent.observe(cmd);
        last = cmd;
    }
}

void banner() {
    std::puts("");
    std::puts("  \x1B[38;2;0;229;255mSUMUX 1.0\x1B[0m  \x1B[38;2;122;146;168m— Smart Universal Machine (emUlator)\x1B[0m");
    std::puts("  \x1B[38;2;0;229;255mPX32 \x1B[0m\x1B[38;2;122;146;168mphoton-ISA virtual machine \x1B[38;2;255;123;0m//\x1B[0m \x1B[38;2;122;146;168m4K photonic framebuffer\x1B[0m");
    std::puts("  \x1B[38;2;255;123;0mCreator & Licensor: Aissa Mohammedi\x1B[0m");
    std::puts("  \x1B[38;2;74;94;114mdeterministic core — constexpr | concepts | fixed pool | barrier | CRC32\x1B[0m");
    std::puts("");
}

} // namespace

int main(int argc, char** argv) {
    banner();

    // ---------------- CLI ----------------
    gfx::RenderMode mode = gfx::RenderMode::PHOTON;
    std::string scan_dir = ".";
    std::string outdir = ".";
    std::uint64_t max_cycles = 20'000'000;
    std::uint32_t photons = PHOTONS;
    bool monitor = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--mode" && i + 1 < argc) {
            const std::string m = argv[++i];
            if (m == "metal") mode = gfx::RenderMode::METAL;
            else if (m == "photo") mode = gfx::RenderMode::PHOTO;
            else mode = gfx::RenderMode::PHOTON;
        } else if (a == "--scan" && i + 1 < argc) scan_dir = argv[++i];
        else if (a == "--outdir" && i + 1 < argc) outdir = argv[++i];
        else if (a == "--photons" && i + 1 < argc) photons = std::uint32_t(std::atoi(argv[++i]));
        else if (a == "--monitor") monitor = true;
        else if (a == "--quiet") {}
    }

    // ---------------- 1. hardware autodetection ----------------
    const auto cpu = ai::detect_cpu();
    std::puts("\x1B[38;2;255;123;0m[autodetect]\x1B[0m hardware");
    std::printf("  cpu          : %s (%s)\n", cpu.brand.c_str(), cpu.vendor.c_str());
    std::printf("  family/model : %u/%u   logical cores : %u\n",
                cpu.cpu_family, cpu.cpu_model, cpu.logical);
    std::printf("  isa          : sse4.2=%d avx2=%d avx512=%d aes=%d  cache-line=%u B\n",
                int(cpu.sse42), int(cpu.avx2), int(cpu.avx512), int(cpu.aes), cpu.cache_line);

    // ---------------- 2. media autodetection ----------------
    std::puts("\x1B[38;2;255;123;0m[autodetect]\x1B[0m storage media (ZIP / ISO / IMG)");
    auto media = storage::scan_directory(scan_dir);
    if (media.empty()) std::puts("  (no bootable media found in scan directory)");
    std::uint32_t mounted_idx = 0;
    for (std::size_t i = 0; i < media.size(); ++i) {
        const auto& m = media[i];
        std::printf("  [%s] %-40s %s\n",
                    m.is_bootable() ? "\x1B[38;2;0;229;255mBOOT\x1B[0m" : "info ",
                    std::filesystem::path(m.path).filename().string().substr(0, 40).c_str(),
                    m.kind_name().c_str());
        if (m.kind == storage::DetectedMedia::Kind::ZIP && !m.entries.empty()) {
            for (std::size_t e = 0; e < m.entries.size() && e < 4; ++e)
                std::printf("       · %-38s %8u B\n",
                            m.entries[e].name.substr(0, 38).c_str(),
                            m.entries[e].uncompressed_size);
            if (m.entries.size() > 4)
                std::printf("       · … %zu more entries\n", m.entries.size() - 4);
        }
        if (m.kind == storage::DetectedMedia::Kind::ISO)
            std::printf("       · volume label: \x1B[38;2;0;229;255m%s\x1B[0m\n",
                        m.volume_label.c_str());
        if (m.is_bootable() && mounted_idx == 0) mounted_idx = std::uint32_t(i);
    }

    // ---------------- 3. machine + firmware ----------------
    std::puts("\x1B[38;2;255;123;0m[sumux]\x1B[0m machine init — PX32 photon core");
    gfx::Framebuffer fb(det::UHD_4K);
    fb.set_threads(std::max<std::size_t>(std::thread::hardware_concurrency(), 1));

    vm::CpuCore cpu32;
    vm::PhotonDevice photon_dev{fb.events(), fb.pixel_count(), 0};
    vm::UartDevice uart;
    cpu32.attach(photon_dev, uart);
    cpu32.ram.advise_huge_pages();            // [Tech #16] 2 MiB THP best effort

    vm::PhotonProgram prog;
    prog.build(det::UHD_4K.width, det::UHD_4K.height, photons, SEED);
    cpu32.load_program(prog.code);
    // poke palette + message into guest RAM (1 char per 32-bit word)
    const auto pal = prog.palette();
    for (std::size_t i = 0; i < pal.size(); ++i)
        cpu32.poke_word(prog.palette_addr + std::uint32_t(i) * 4, pal[i]);
    for (std::size_t i = 0; i < prog.message.size(); ++i)
        cpu32.poke_word(prog.message_addr + std::uint32_t(i) * 4,
                        std::uint32_t(prog.message[i]));

    std::printf("  firmware     : %zu PX32 instructions (%.1f KiB) — built-in assembler\n",
                prog.code.size(), double(prog.code.size()) * 4 / 1024.0);
    std::printf("  framebuffer  : %ux%u (UHDTV1 / BT.2020) = %zu pixels\n",
                det::UHD_4K.width, det::UHD_4K.height, det::UHD_4K.pixel_count());

    // ---------------- 4. run (snapshot first) ----------------
    const auto snap = cpu32.snapshot();        // [Tech #20]
    const std::uint64_t t0 = det::nanos_now(); // [Tech #9] steady_clock only
    cpu32.run(max_cycles);
    const std::uint64_t t1 = det::nanos_now();
    const std::uint64_t ram_crc_1 = cpu32.regs[31];

    std::puts("\x1B[38;2;255;123;0m[sumux]\x1B[0m guest executed");
    std::printf("  cycles       : %llu   retired: %llu   %s\n",
                (unsigned long long)cpu32.cycles, (unsigned long long)cpu32.retired,
                cpu32.halted ? "HALTED (clean)" : "cycle-limit stop");
    std::printf("  wall         : %llu us (steady_clock)\n",
                (unsigned long long)((t1 - t0) / 1000));
    std::printf("  photon writes: %llu onto 4K field\n", (unsigned long long)photon_dev.writes);
    std::printf("  guest crc32  : %08llX  (computed in-guest by SYS 1)\n",
                (unsigned long long)ram_crc_1);
    std::printf("  guest uart   : \x1B[38;2;0;229;255m%s\x1B[0m\n",
                uart.out.substr(0, 68).c_str());

    // ---------------- 5. tensor self-test (host) ----------------
    std::puts("\x1B[38;2;255;123;0m[tensor]\x1B[0m deterministic self-test (consteval shapes, blocked matmul)");
    tensor::TensorCore tc;
    tc.fill(SEED);
    tc.matmul_blocked();
    const std::uint32_t tc_crc = tc.crc();
    const auto sm = tc.softmax_row0();
    std::printf("  16x16 blocked matmul : crc32=%08llX   softmax[0..3]=%.4f %.4f %.4f %.4f\n",
                (unsigned long long)tc_crc, sm[0], sm[1], sm[2], sm[3]);

    // ---------------- 6. render ----------------
    std::puts("\x1B[38;2;255;123;0m[render]\x1B[0m 4K post — bloom + tone-map");
    std::error_code ec;
    std::filesystem::create_directories(outdir, ec);   // ensure output dir exists
    fb.draw_backdrop(SEED ^ 0xA5A5u, 9000);
    const std::uint64_t r0 = det::nanos_now();
    fb.apply_psf(9);                                   // optical point-spread
    fb.apply_bloom(fb_threads(), 3);
    fb.tone_map(mode);
    const std::uint64_t r1 = det::nanos_now();
    const std::uint32_t fb_crc_1 = fb.crc();
    std::printf("  bloom        : %llu ms on %zu threads (std::barrier)\n",
                (unsigned long long)((r1 - r0) / 1'000'000), fb_threads());
    std::printf("  mode         : %s   framebuffer crc32 = %08llX\n",
                gfx::RENDER_MODE_NAMES[static_cast<int>(mode)], (unsigned long long)fb_crc_1);

    const std::string png = outdir + "/SUMUX_photon_4K_" +
                            std::string(gfx::RENDER_MODE_NAMES[static_cast<int>(mode)]) + ".png";
    if (gfx::PngWriter::write_rgb(png.c_str(), det::UHD_4K.width, det::UHD_4K.height,
                                  std::span<const std::uint32_t>(fb.data(), fb.pixel_count())))
        std::printf("  written      : %s (%.1f MiB RGB888)\n", png.c_str(),
                    double(det::UHD_4K.byte_size()) / (1024.0 * 1024.0));
    else
        std::printf("  write FAILED : %s\n", png.c_str());

    // ---------------- 7. determinism proof: re-run everything ----------------
    std::puts("\x1B[38;2;255;123;0m[verify]\x1B[0m determinism — full re-run, CRC must match");
    gfx::Framebuffer fb2(det::UHD_4K);
    fb2.set_threads(fb_threads());
    vm::CpuCore cpu2;
    vm::PhotonDevice pd2{fb2.events(), fb2.pixel_count(), 0};
    vm::UartDevice uart2;
    cpu2.attach(pd2, uart2);
    cpu2.load_program(prog.code);
    for (std::size_t i = 0; i < pal.size(); ++i)
        cpu2.poke_word(prog.palette_addr + std::uint32_t(i) * 4, pal[i]);
    for (std::size_t i = 0; i < prog.message.size(); ++i)
        cpu2.poke_word(prog.message_addr + std::uint32_t(i) * 4,
                       std::uint32_t(prog.message[i]));
    cpu2.run(max_cycles);
    fb2.draw_backdrop(SEED ^ 0xA5A5u, 9000);
    fb2.apply_psf(9);
    fb2.apply_bloom(fb_threads(), 3);
    fb2.tone_map(mode);
    const std::uint32_t fb_crc_2 = fb2.crc();
    const std::uint64_t ram_crc_2 = cpu2.regs[31];
    tensor::TensorCore tc2; tc2.fill(SEED); tc2.matmul_blocked();

    const bool deterministic =
        fb_crc_1 == fb_crc_2 && ram_crc_1 == ram_crc_2 && tc_crc == tc2.crc();
    std::printf("  guest crc    : %08llX == %08llX   %s\n",
                (unsigned long long)ram_crc_1, (unsigned long long)ram_crc_2,
                ram_crc_1 == ram_crc_2 ? "OK" : "MISMATCH");
    std::printf("  frame crc    : %08llX == %08llX   %s\n",
                (unsigned long long)fb_crc_1, (unsigned long long)fb_crc_2,
                fb_crc_1 == fb_crc_2 ? "OK" : "MISMATCH");
    std::printf("  tensor crc   : %08llX == %08llX   %s\n",
                (unsigned long long)tc_crc, (unsigned long long)tc2.crc(),
                tc_crc == tc2.crc() ? "OK" : "MISMATCH");
    std::printf("  verdict      : %s\n",
                deterministic ? "\x1B[38;2;0;229;255mDETERMINISTIC — identical across runs\x1B[0m"
                              : "\x1B[38;2;255;123;0mNON-DETERMINISTIC (bug!)\x1B[0m");
    (void)snap;   // snapshot retained for future replay/debug features

    // ---------------- 8. optional monitor ----------------
    if (monitor) run_monitor(prog, media);

    std::puts("");
    return deterministic ? 0 : 1;
}
