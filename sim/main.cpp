// PC environment only: staged ROM bytes, management bus and disk/keyboard.
// CPU execution and peripherals remain in RTL. No instruction emulation here.
#include "Vz86_pc_sim.h"
#include "Vz86_pc_sim__Dpi.h"
#include "verilated.h"
#include "verilated_save.h"
#include "checkpoint.h"
#include "cosim_host.h"
#include "portable.h"
#include "guest_memory.h"
#include "snapshot.h"
#include "zfile.h"
#include "ide_hps.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef Z86_SDL
// Interactive SDL2 front end: VGA scanout from the platform's video pins
// and PS/2 set-2 keys from scancode.h.
#include <SDL.h>
#include <map>
using std::map;
using std::pair;
using std::vector;
#include "scancode.h"
#endif

uint64_t g_ide_time = 0;

static std::vector<uint8_t> load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read input file");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    VerilatedContext context;
#if defined(Z86_THREADS) && Z86_THREADS > 0
    context.threads(Z86_THREADS);
#else
    context.threads(1);
#endif
    context.commandArgs(argc, argv);
    Vz86_pc_sim tb{&context};
    std::string bios, vgabios, disk;
    uint64_t limit = 5000000;
    uint64_t settle_cycles = 256;
    unsigned extended_kb = 15360;
    uint64_t console_period = 1000000;
    uint64_t checkpoint_at = 0;
    std::string checkpoint, restore, checkpoint_identity;
    std::vector<std::pair<unsigned, std::vector<uint8_t>>> key_events;
    // Keys queued at an absolute cycle, for input after POST codes stop
    // changing (DOS programs). Not checkpointed: give cycles after a restore.
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> cycle_keys;
    int stop_post = -1;
    bool sdl = false;
    bool cosim = false;
    // Portable snapshots (README): taken under --cosim at the first ready
    // instruction boundary at or after snapshot_at, then every snapshot_every.
    std::string snapshot_dir, restore_snapshot;
    uint64_t snapshot_at = 0, snapshot_every = 0;
    size_t snapshot_keep = 30;
    // Performance counters (rtl/perf.sv) over [perf_start, perf_end) cycles,
    // and PERF_MARK records at each retirement of a listed CS:IP.
    uint64_t perf_start = UINT64_MAX, perf_end = UINT64_MAX;
    std::vector<std::pair<uint16_t, uint32_t>> perf_marks;
    // Raw memory snapshot boot: a whole-memory image whose C0000-FFFFF window
    // replaces the ROM files and whose reset vector jumps to a restore stub.
    std::string load_ram;
    std::string screenshot;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--sdl") sdl = true;
        else if (arg == "--cosim") cosim = true;
        else if (arg == "--snapshot-dir" && i+1 < argc) snapshot_dir = argv[++i];
        else if (arg == "--snapshot-at" && i+1 < argc) snapshot_at = std::stoull(argv[++i]);
        else if (arg == "--snapshot-every" && i+1 < argc) snapshot_every = std::stoull(argv[++i]);
        else if (arg == "--snapshot-keep" && i+1 < argc) snapshot_keep = std::stoull(argv[++i]);
        else if (arg == "--restore-snapshot" && i+1 < argc) restore_snapshot = argv[++i];
        else if (arg == "--perf-window" && i+1 < argc) {
            std::string window = argv[++i];
            const auto colon = window.find(':');
            if (colon == std::string::npos) throw std::runtime_error("--perf-window START:END");
            perf_start = std::stoull(window.substr(0, colon));
            perf_end = std::stoull(window.substr(colon + 1));
        }
        else if (arg == "--perf-mark" && i+1 < argc) {
            std::stringstream list(argv[++i]);
            for (std::string mark; std::getline(list, mark, ',');) {
                const auto colon = mark.find(':');
                if (colon == std::string::npos) throw std::runtime_error("--perf-mark CS:IP[,CS:IP...] in hexadecimal");
                perf_marks.emplace_back(std::stoul(mark.substr(0, colon), nullptr, 16),
                                        std::stoul(mark.substr(colon + 1), nullptr, 16));
            }
        }
        else if (arg == "--load-ram" && i+1 < argc) load_ram = argv[++i];
        else if (arg == "--screenshot" && i+1 < argc) screenshot = argv[++i];
        else if (arg == "--bios" && i+1 < argc) bios = argv[++i];
        else if (arg == "--vgabios" && i+1 < argc) vgabios = argv[++i];
        else if (arg == "--disk" && i+1 < argc) disk = argv[++i];
        else if (arg == "--cycles" && i+1 < argc) limit = std::stoull(argv[++i]);
        else if (arg == "--stop-post" && i+1 < argc) stop_post = std::stoi(argv[++i], nullptr, 0);
        else if (arg == "--settle-cycles" && i+1 < argc) settle_cycles = std::stoull(argv[++i]);
        else if (arg == "--extended-kb" && i+1 < argc) extended_kb = std::stoul(argv[++i]);
        else if (arg == "--console-period" && i+1 < argc) console_period = std::stoull(argv[++i]);
        else if (arg == "--checkpoint" && i+1 < argc) checkpoint = argv[++i];
        else if (arg == "--checkpoint-at" && i+1 < argc) checkpoint_at = std::stoull(argv[++i]);
        else if (arg == "--checkpoint-identity" && i+1 < argc) checkpoint_identity = argv[++i];
        else if (arg == "--restore" && i+1 < argc) restore = argv[++i];
        else if (arg == "--keys-at-post" && i+1 < argc) {
            std::string event = argv[++i];
            auto colon = event.find(':');
            if (colon == std::string::npos || (event.size()-colon-1)%2) throw std::runtime_error("Invalid keyboard event");
            std::vector<uint8_t> bytes;
            for (size_t pos = colon+1; pos < event.size(); pos += 2)
                bytes.push_back(std::stoul(event.substr(pos, 2), nullptr, 16));
            key_events.emplace_back(std::stoul(event.substr(0, colon), nullptr, 0), bytes);
        }
        else if (arg == "--keys-at-cycle" && i+1 < argc) {
            std::string event = argv[++i];
            auto colon = event.find(':');
            if (colon == std::string::npos || (event.size()-colon-1)%2) throw std::runtime_error("Invalid keyboard event");
            std::vector<uint8_t> bytes;
            for (size_t pos = colon+1; pos < event.size(); pos += 2)
                bytes.push_back(std::stoul(event.substr(pos, 2), nullptr, 16));
            cycle_keys.emplace_back(std::stoull(event.substr(0, colon), nullptr, 0), bytes);
        }
        else if (arg[0] != '+') throw std::runtime_error("Unknown argument: " + arg);
    }
    if (!snapshot_dir.empty() && !cosim)
        throw std::runtime_error("--snapshot-dir needs --cosim (the reference supplies the CPU state)");
    if (!restore_snapshot.empty() && (!restore.empty() || disk.empty()))
        throw std::runtime_error("--restore-snapshot needs --disk with the snapshot's base image, and no --restore");
    if (cosim) {
        // The reference's state is not checkpointed: a run starts at reset
        // or from a portable snapshot.
        if (!restore.empty()) throw std::runtime_error("--cosim cannot resume a checkpoint");
        // rtl/cosim.sv makes its DPI calls only with +cosim.
        const char* plusarg[] = {"+cosim"};
        context.commandArgsAdd(1, plusarg);
    }
#ifndef Z86_SDL
    if (sdl) throw std::runtime_error("--sdl needs the SDL build: make sdl");
#endif
    if (!load_ram.empty() && (!restore.empty() || !restore_snapshot.empty() || cosim))
        throw std::runtime_error("--load-ram starts a run; it cannot be combined with a restore or --cosim");
    if (!checkpoint.empty() && (!checkpoint_at || checkpoint_identity.empty()))
        throw std::runtime_error("Checkpoint requires cycle and input identity");
    if (extended_kb > 15360) throw std::runtime_error("Extended memory exceeds the configured 16 MiB PC");
    std::vector<uint8_t> staging(1024*1024, 0xff), ram_image;
    if (!load_ram.empty()) {
        ram_image = load(load_ram);
        if (ram_image.size() < staging.size()) throw std::runtime_error("--load-ram image is smaller than 1 MiB");
        std::copy(ram_image.begin(), ram_image.begin() + staging.size(), staging.begin());
    } else {
        auto rom = load(bios);
        if (rom.size() != 65536 && rom.size() != 131072) throw std::runtime_error("BIOS must be 64 or 128 KiB");
        std::copy(rom.begin(), rom.end(), staging.end() - rom.size());
        if (!vgabios.empty()) {
            auto vga = load(vgabios);
            if (vga.size() > 65536) throw std::runtime_error("VGA BIOS too large");
            std::copy(vga.begin(), vga.end(), staging.begin() + 0xc0000);
        }
    }
    guest_memory_init(&tb);
    // KV260 memory: the ROMs live in the DDR array the L2 fronts.
    guest_memory_stage_roms(staging);
    HpsIde ide(0, 0xf000);
    ide.set_debug(true);
    if (!disk.empty() && !ide.open(disk)) throw std::runtime_error("Cannot open disk image");
    tb.clk_sys = 0;
    tb.reset = 1;
    tb.status = 0;
    tb.sim_kbd_host_data_clear = 0;
    bool response_valid = false;
    uint64_t response_data = 0;
#ifdef Z86_SDL
    // Scanout capture: one RGBA8888 word per enabled pixel, published at VSYNC.
    constexpr int H_RES = 1024, V_RES = 768;
    std::vector<uint32_t> screen(H_RES * V_RES, 0x000000ff), present(screen);
    int scan_x = 0, scan_y = 0, frame_x_max = 0, frame_line_max = 0;
    int res_x = 720, res_y = 400;
    bool prev_vs = false, prev_de = false, present_dirty = false;
    auto sample_video = [&]() {
        if (tb.video_vs && !prev_vs) {
            if (frame_x_max >= 320) res_x = std::min(frame_x_max, H_RES);
            if (frame_line_max >= 200) res_y = std::min(frame_line_max, V_RES);
            static int logged_x = 0, logged_y = 0;
            if (res_x != logged_x || res_y != logged_y) {
                std::cout << "VIDEO cycle=" << g_ide_time << " frame=" << res_x << "x" << res_y << "\n";
                logged_x = res_x; logged_y = res_y;
            }
            present = screen;
            present_dirty = true;
            scan_x = scan_y = frame_x_max = frame_line_max = 0;
        }
        prev_vs = tb.video_vs;
        if (!tb.ce_pixel) return;
        if (tb.video_de && !prev_de) {
            scan_x = 0;
            if (frame_line_max != 0 && scan_y + 1 < V_RES) scan_y++;
            if (scan_y + 1 > frame_line_max) frame_line_max = scan_y + 1;
        }
        if (tb.video_de) {
            if (scan_x < H_RES && scan_y < V_RES)
                screen[scan_y * H_RES + scan_x] = (uint32_t(tb.video_r) << 24) |
                    (uint32_t(tb.video_g) << 16) | (uint32_t(tb.video_b) << 8) | 0xff;
            if (++scan_x > frame_x_max) frame_x_max = scan_x;
        }
        prev_de = tb.video_de;
    };
#endif
    auto edge = [&]() {
        tb.ddram_busy = 0;
        tb.ddram_dout_ready = response_valid;
        tb.ddram_dout = response_data;
        bool request = tb.ddram_rd && !tb.ddram_busy;
        uint64_t address = uint64_t(tb.ddram_addr) << 3;
        tb.clk_sys = 1;
        context.timeInc(5);
        tb.eval();
#ifdef Z86_SDL
        if (sdl) sample_video();
#endif
        response_valid = request;
        response_data = 0;
        if (request && address >= 0x30000000 && address + 8 <= 0x30100000)
            for (int lane = 0; lane < 8; lane++)
                response_data |= uint64_t(staging[address - 0x30000000 + lane]) << (lane*8);
        tb.clk_sys = 0;
        context.timeInc(5);
        tb.eval();
    };
    // Initialize model storage once, before either cold reset or deserialization.
    tb.eval();
    svScope observe = svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu.cpu.pc_observe");
    if (!observe) throw std::runtime_error("PC observer DPI scope missing");
    svSetScope(observe);
    auto management_write = [&](uint16_t address, uint16_t value) {
        tb.mgmt_address = address; tb.mgmt_writedata = value; tb.mgmt_write = 1;
        edge(); tb.mgmt_write = 0; edge();
    };
    // Deterministic CMOS seed, matching the original harness's 2024-01-01 epoch.
    uint8_t cmos[128] = {};
    cmos[6] = 2; cmos[7] = 1; cmos[8] = 1; cmos[9] = 0x24;
    cmos[0xa] = 0x26; cmos[0xb] = 2; cmos[0xd] = 0x80;
    cmos[0x12] = disk.empty() ? 0 : 0xf0; cmos[0x14] = 0x4e;
    cmos[0x15] = 0x80; cmos[0x16] = 2;
    cmos[0x17] = cmos[0x30] = extended_kb & 0xff;
    cmos[0x18] = cmos[0x31] = extended_kb >> 8;
    cmos[0x19] = disk.empty() ? 0 : 0x2f;
    cmos[0x32] = 0x20; cmos[0x37] = 0x20;
    // Match z86-ide.c: use LBA (255-head) translation for >504 MiB disks (NTFS/FAT32).
    cmos[0x39] = (!disk.empty() && ide.total_sectors() > 1032192u) ? 1 : 2;
    unsigned sum = 0;
    for (int i = 0x10; i <= 0x2d; i++) sum += cmos[i];
    cmos[0x2e] = sum >> 8; cmos[0x2f] = sum;
    std::deque<uint8_t> keyboard;
    uint8_t key_argument = 0;
    unsigned previous_post = 0;
    uint64_t finish_wait = 0;
    uint64_t cycle = 0;
    if (cosim) cosim_host_enable(&tb, 16, &cycle);
    std::string bios_line;
    bool saw_boot_sector = false;
    // Portable snapshots: the harness's own state, with the disk as the
    // sectors that differ from the base image (the pinned IDE serializes the
    // whole image).
    std::vector<uint8_t> disk_base;
    std::string disk_sha;
    auto disk_base_image = [&]() -> const std::vector<uint8_t>& {
        if (disk_base.empty() && !disk.empty()) {
            disk_base = load(disk);
            disk_sha = portable_sha256(disk);
        }
        return disk_base;
    };
    auto write_harness = [&](std::ostream& out, uint64_t next_cycle) {
        save_value(out, uint32_t(1)); save_value(out, context.time());
        save_value(out, next_cycle); save_value(out, g_ide_time);
        save_value(out, response_valid); save_value(out, response_data);
        save_bytes(out, keyboard); save_value(out, key_argument);
        save_value(out, previous_post); save_value(out, finish_wait);
        save_value(out, bios_line); save_value(out, saw_boot_sector);
        std::ostringstream ide_out(std::ios::binary);
        ide.save(ide_out);
        std::string packed;
        if (!portable_pack_ide(ide_out.str(), disk_base_image(), packed))
            throw std::runtime_error("snapshot: the IDE state does not hold the base disk image");
        save_value(out, packed);
    };
    auto read_harness = [&](std::istream& in) {
        in.exceptions(std::ios::badbit | std::ios::failbit);
        uint32_t version;
        uint64_t time;
        load_value(in, version);
        if (version != 1) throw std::runtime_error("Unknown snapshot harness version");
        load_value(in, time); context.time(time);
        load_value(in, cycle); load_value(in, g_ide_time);
        load_value(in, response_valid); load_value(in, response_data);
        load_bytes(in, keyboard); load_value(in, key_argument);
        load_value(in, previous_post); load_value(in, finish_wait);
        load_value(in, bios_line); load_value(in, saw_boot_sector);
        std::string packed, stream;
        load_value(in, packed);
        if (!portable_unpack_ide(packed, disk_base_image(), stream))
            throw std::runtime_error("snapshot: cannot rebuild the IDE state from the disk image");
        std::istringstream ide_in(stream, std::ios::binary);
        ide.load(ide_in);
    };
    auto read_text = [](const std::string& path) {
        FILE* f = zfile_open_read(path);
        std::string data;
        char buf[1 << 16];
        for (size_t n; f && (n = fread(buf, 1, sizeof(buf), f)) > 0;) data.append(buf, n);
        if (!zfile_close(f, path)) throw std::runtime_error("cannot read " + path);
        return data;
    };
    if (!restore_snapshot.empty()) {
        namespace fs = std::filesystem;
        fs::path dir(restore_snapshot);
        if (!fs::exists(dir / "arch.txt") && fs::exists(dir / "latest.txt")) {
            std::ifstream in(dir / "latest.txt");
            std::string line;
            std::getline(in, line);
            dir = line;
        }
        std::map<std::string, std::string> meta;
        {
            std::ifstream in(dir / "meta.txt");
            std::string k, v;
            while (in >> k >> v) meta[k] = v;
        }
        disk_base_image();
        if (meta["disk_sha256"] != disk_sha)
            throw std::runtime_error("--disk is not the snapshot's base image (sha256 " + meta["disk_sha256"] + ")");
        // Reset the whole system (z86 included), then overwrite everything but
        // the CPU by name. The memory model's speed follows this run's +fast_mem.
        for (int i = 0; i < 16; i++) edge();
#ifndef Z86_KV260_MEMORY
        auto& fast = tb.z86_pc_sim->__PVT__simulated_de10_guest_memory__DOT__memory__DOT__fast_mem;
        const auto fast_mem = fast;
#endif
        if (!snapshot_load_state(&tb, (dir / "state.bin.zst").string()))
            throw std::runtime_error("cannot read " + (dir / "state.bin.zst").string());
#ifndef Z86_KV260_MEMORY
        fast = fast_mem;
#endif
        {
            std::istringstream in(read_text((dir / "harness.bin.zst").string()), std::ios::binary);
            read_harness(in);
        }
        std::vector<uint8_t> ram;
        ArchState arch;
        if (!portable_load_ram(dir.string(), ram) || !portable_load_arch((dir / "arch.txt").string(), arch))
            throw std::runtime_error("cannot read the RAM or architectural state in " + dir.string());
        portable_ram_to_sdram(&tb, ram.data(), ram.size());
        if (cosim && !cosim_host_load_reference((dir / "cosim.bin.zst").string(), ram.data(), ram.size()))
            throw std::runtime_error("cannot restore the co-simulation reference from " + dir.string());
        portable_load_cpu(arch);
        std::cout << "SNAPSHOT_RESTORED " << dir.string() << " cycle=" << cycle << "\n";
    } else if (restore.empty()) {
        for (int i = 0; i < 16; i++) edge();
        // The boot copier still moves C0000-FFFFF (and the reset alias) from
        // the staged window after reset; the rest of the image is guest RAM
        // below the BIOS mirror at FC0000.
        if (!ram_image.empty()) {
            guest_memory_load(ram_image.data(), std::min<size_t>(ram_image.size(), 0xFC0000));
            std::cout << "LOAD_RAM " << load_ram << " bytes=" << ram_image.size() << "\n";
        }
        tb.reset = 0;
        for (int i = 0; i < 128; i++) management_write(0xf400+i, cmos[i]);
    } else {
        VerilatedRestore model;
        model.open(restore + "/model.vlt");
        model >> tb;
        model.close();
        std::ifstream in(restore + "/host.bin", std::ios::binary);
        in.exceptions(std::ios::badbit | std::ios::failbit);
        uint32_t version;
        uint64_t time, count;
        load_value(in, version);
        if (version != 1) throw std::runtime_error("Unknown PC checkpoint version");
        load_value(in, time); context.time(time);
        load_value(in, cycle);
        load_value(in, g_ide_time);
        load_value(in, response_valid); load_value(in, response_data);
        load_bytes(in, keyboard); load_value(in, key_argument);
        load_value(in, previous_post); load_value(in, finish_wait);
        load_value(in, bios_line); load_value(in, saw_boot_sector);
        load_value(in, count);
        if (count > 1024) throw std::runtime_error("Invalid checkpoint event count");
        key_events.resize(count);
        for (auto& event : key_events) {
            load_value(in, event.first); load_bytes(in, event.second);
        }
        // Jitter is never enabled in this harness. The pinned IDE serializer
        // preserves the management FSM, pending transfer and entire disk overlay.
        ide.load(in);
        std::cout << "RESTORED cycle=" << cycle << "\n";
    }
    pc_open_trace(false);
    pc_dump_console(cycle);
    auto save_checkpoint = [&](uint64_t next_cycle) {
        namespace fs = std::filesystem;
        const auto temp = checkpoint + ".tmp";
        if (fs::exists(checkpoint) || fs::exists(temp))
            throw std::runtime_error("Checkpoint path already exists");
        fs::create_directories(temp);
        pc_close_trace();
        {
            VerilatedSave model;
            model.open(temp + "/model.vlt");
            model << tb;
            model.close();
        }
        {
            std::ofstream out(temp + "/host.bin", std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            save_value(out, uint32_t(1)); save_value(out, context.time());
            save_value(out, next_cycle); save_value(out, g_ide_time);
            save_value(out, response_valid); save_value(out, response_data);
            save_bytes(out, keyboard); save_value(out, key_argument);
            save_value(out, previous_post); save_value(out, finish_wait);
            save_value(out, bios_line); save_value(out, saw_boot_sector);
            save_value(out, uint64_t(key_events.size()));
            for (const auto& event : key_events) {
                save_value(out, event.first); save_bytes(out, event.second);
            }
            ide.save(out);
            out.close();
        }
        fs::copy_file(checkpoint_identity, temp + "/identity.json");
        fs::rename(temp, checkpoint);
        pc_open_trace(true);
        std::cout << "CHECKPOINT cycle=" << next_cycle << "\n";
    };
    uint64_t next_snapshot = snapshot_dir.empty() ? UINT64_MAX : std::max(snapshot_at, cycle + 1);
    // Twenty counters, in pc_perf_sample's argument order. The cache
    // counters (12..19) are z86's own 32-bit totals; a window's difference
    // is taken modulo 2^32.
    using PerfSample = std::array<unsigned long long, 20>;
    auto perf_sample = [&]() {
        PerfSample v{};
        const svScope previous = svSetScope(svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu.cpu.pc_perf"));
        pc_perf_sample(&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11],
                       &v[12], &v[13], &v[14], &v[15], &v[16], &v[17], &v[18], &v[19]);
        svSetScope(previous);
        return v;
    };
    if (perf_marks.size() > 8) throw std::runtime_error("--perf-mark takes at most 8 addresses");
    for (size_t i = 0; i < perf_marks.size(); i++) {
        const svScope previous = svSetScope(svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu.cpu.pc_perf"));
        pc_perf_set_mark(int(i), perf_marks[i].first, perf_marks[i].second);
        svSetScope(previous);
    }
    PerfSample perf_begin{};
    bool perf_open = false;
    auto perf_report = [&](uint64_t end_cycle) {
        const PerfSample now = perf_sample();
        PerfSample d;
        for (size_t i = 0; i < d.size(); i++)
            d[i] = i >= 12 ? uint32_t(now[i] - perf_begin[i]) : now[i] - perf_begin[i];
        const double cycles = double(d[0]), x86 = double(d[1] ? d[1] : 1);
        std::cout << "PERF window=" << perf_start << ":" << end_cycle << " cycles=" << d[0]
                  << " retired=" << d[1] << " uops=" << d[2] << " bus_reads=" << d[3]
                  << " bus_writes=" << d[4] << " bus_io=" << d[5] << " bus_wait=" << d[6]
                  << " read_busy=" << d[7] << " fetch_requests=" << d[8] << " fetch_wait=" << d[9]
                  << " data_requests=" << d[10] << " data_wait=" << d[11] << "\n";
        std::cout << "PERF caches i_hits=" << d[12] << " i_misses=" << d[13] << " i_replays=" << d[14]
                  << " d_hits=" << d[15] << " d_misses=" << d[16] << " d_joins=" << d[17]
                  << " l2_hits=" << d[18] << " l2_misses=" << d[19] << "\n";
        std::cout << std::fixed << std::setprecision(3) << "PERF cpi=" << cycles / x86
                  << " uops_per_insn=" << d[2] / x86 << " reads_per_insn=" << d[3] / x86
                  << " fetches_per_insn=" << d[8] / x86 << " data_per_insn=" << d[10] / x86
                  << " read_busy_pct=" << 100.0 * d[7] / (cycles ? cycles : 1)
                  << " cycles_per_read=" << double(d[7]) / (d[3] ? d[3] : 1) << std::defaultfloat << "\n";
        perf_open = false;
    };
    auto save_snapshot = [&](uint64_t next_cycle, const ArchState& arch) {
        namespace fs = std::filesystem;
        std::ostringstream name;
        name << "snap_" << std::setw(16) << std::setfill('0') << next_cycle;
        const fs::path final_dir = fs::path(snapshot_dir) / name.str();
        const fs::path tmp_dir = fs::path(snapshot_dir) / (name.str() + ".tmp");
        fs::remove_all(tmp_dir);
        fs::create_directories(tmp_dir);
        size_t ram_bytes;
        const uint8_t* ram = cosim_host_ram(ram_bytes);
        const size_t ram_diffs = portable_compare_sdram(&tb, ram, ram_bytes);
        std::string ram_key;
        // Guest RAM comes from the reference (architectural); the rest by name.
        if (!snapshot_save_state(&tb, (tmp_dir / "state.bin.zst").string(), {"guest_memory__DOT__memory__DOT__mem"}) ||
            !portable_save_ram(ram, ram_bytes, tmp_dir.string(), (fs::path(snapshot_dir) / "keys").string(),
                               next_cycle, ram_key) ||
            !portable_save_arch((tmp_dir / "arch.txt").string(), arch) ||
            !cosim_host_save_reference((tmp_dir / "cosim.bin.zst").string()))
            throw std::runtime_error("snapshot save failed");
        {
            std::ostringstream out(std::ios::binary);
            write_harness(out, next_cycle);
            const std::string data = out.str(), path = (tmp_dir / "harness.bin.zst").string();
            FILE* f = zfile_open_write(path);
            const bool ok = f && fwrite(data.data(), 1, data.size(), f) == data.size();
            if (!zfile_close(f, path) || !ok) throw std::runtime_error("snapshot save failed: " + path);
        }
        {
            std::ofstream meta(tmp_dir / "meta.txt");
            meta << "cycle " << next_cycle << "\n" << "cs " << std::hex << arch.seg[1] << "\n"
                 << "eip " << arch.eip << std::dec << "\n" << "disk " << disk << "\n"
                 << "disk_sha256 " << disk_sha << "\n" << "ram_key " << ram_key << "\n"
                 << "ram_diffs " << ram_diffs << "\n";
        }
        fs::remove_all(final_dir);
        fs::rename(tmp_dir, final_dir);
        std::ofstream(fs::path(snapshot_dir) / "latest.txt") << final_dir.string() << "\n";
        std::vector<fs::path> entries;
        for (const auto& entry : fs::directory_iterator(snapshot_dir)) {
            const std::string n = entry.path().filename().string();
            if (entry.is_directory() && n.rfind("snap_", 0) == 0 && n.find(".tmp") == std::string::npos)
                entries.push_back(entry.path());
        }
        std::sort(entries.begin(), entries.end());
        while (snapshot_keep && entries.size() > snapshot_keep) {
            fs::remove_all(entries.front());
            entries.erase(entries.begin());
        }
        // Keyframes that no remaining snapshot uses.
        std::set<std::string> keys_used;
        for (const auto& e : entries) {
            std::ifstream meta(e / "meta.txt");
            std::string k, v;
            while (meta >> k >> v) if (k == "ram_key") keys_used.insert(v);
        }
        const fs::path keydir = fs::path(snapshot_dir) / "keys";
        if (fs::exists(keydir))
            for (const auto& k : fs::directory_iterator(keydir))
                if (!keys_used.count(k.path().filename().string())) fs::remove(k.path());
        std::cout << "SNAPSHOT cycle=" << next_cycle << " " << final_dir.string() << " at "
                  << std::hex << arch.seg[1] << ":" << arch.eip << std::dec
                  << " (RAM differences " << ram_diffs << ")\n";
    };
#ifdef Z86_SDL
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    bool quit = false;
    uint32_t last_render_ms = 0, last_title_ms = 0;
    uint64_t last_title_cycle = cycle;
    if (sdl) {
        if (SDL_Init(SDL_INIT_VIDEO) < 0) throw std::runtime_error(std::string("SDL init: ") + SDL_GetError());
        window = SDL_CreateWindow("z86 PC", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  res_x * 2, res_y * 2, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
        if (!window) throw std::runtime_error(std::string("SDL window: ") + SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) throw std::runtime_error(std::string("SDL renderer: ") + SDL_GetError());
        SDL_RenderSetLogicalSize(renderer, res_x, res_y);
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
                                    SDL_TEXTUREACCESS_STREAMING, H_RES, V_RES);
        if (!texture) throw std::runtime_error(std::string("SDL texture: ") + SDL_GetError());
        SDL_StopTextInput();
    }
    // Key events become PS/2 set-2 bytes on the same queue as scripted input.
    auto queue_sdl_key = [&](SDL_Keycode key, bool pressed) {
        auto it = ps2scancodes.find(key);
        if (it == ps2scancodes.end()) return;
        const auto& bytes = pressed ? it->second.first : it->second.second;
        keyboard.insert(keyboard.end(), bytes.begin(), bytes.end());
    };
    auto poll_sdl = [&]() {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = true;
            else if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_EXPOSED ||
                     e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) present_dirty = true;
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) queue_sdl_key(e.key.keysym.sym, true);
            else if (e.type == SDL_KEYUP) queue_sdl_key(e.key.keysym.sym, false);
        }
        uint32_t now = SDL_GetTicks();
        if (present_dirty && now - last_render_ms >= 33) {
            static int logical_x = 0, logical_y = 0;
            if (res_x != logical_x || res_y != logical_y) {
                SDL_RenderSetLogicalSize(renderer, res_x, res_y);
                logical_x = res_x; logical_y = res_y;
            }
            const SDL_Rect src = {0, 0, res_x, res_y};
            SDL_UpdateTexture(texture, &src, present.data(), H_RES * sizeof(uint32_t));
            SDL_RenderClear(renderer);
            SDL_RenderCopy(renderer, texture, &src, nullptr);
            SDL_RenderPresent(renderer);
            last_render_ms = now;
            present_dirty = false;
        }
        if (now - last_title_ms >= 1000) {
            char title[160];
            double mhz = last_title_ms ? (cycle - last_title_cycle) / ((now - last_title_ms) * 1000.0) : 0.0;
            snprintf(title, sizeof(title), "z86 PC - %.3f MHz - cycle %llu - %04x:%08x - POST %02x",
                     mhz, (unsigned long long)cycle, unsigned(tb.dbg_cs), unsigned(tb.dbg_eip),
                     unsigned(tb.dbg_post_code));
            SDL_SetWindowTitle(window, title);
            last_title_ms = now;
            last_title_cycle = cycle;
        }
    };
#endif
    for (; cycle < limit && !context.gotFinish() && !cosim_host_stopped(); cycle++) {
        g_ide_time = cycle;
        ide.tick(tb);
        tb.sim_kbd_data_valid = 0;
        if ((cycle % 20000) == 0 && !keyboard.empty()) {
            tb.sim_kbd_data = keyboard.front(); keyboard.pop_front();
            tb.sim_kbd_data_valid = 1;
        }
        tb.sim_kbd_host_data_clear = !!(tb.sim_kbd_host_data & 0x100);
        if (tb.sim_kbd_host_data_clear) {
            uint8_t command = tb.sim_kbd_host_data;
            if (key_argument) {
                keyboard.push_back(0xfa);
                if (key_argument == 0xf0 && command == 0) keyboard.push_back(2);
                key_argument = 0;
            }
            else if (command == 0xee) keyboard.push_back(0xee);
            else {
                keyboard.push_back(0xfa);
                if (command == 0xff) keyboard.push_back(0xaa);
                if (command == 0xf2) { keyboard.push_back(0xab); keyboard.push_back(0x83); }
                if (command == 0xed || command == 0xf0 || command == 0xf3) key_argument = command;
            }
        }
        edge();
        if (tb.dbg_uart_we) {
            char ch = tb.dbg_uart_byte;
            if (ch == '\n') {
                std::cout << "BIOS " << bios_line << "\n";
                bios_line.clear();
            } else if (ch != '\r') bios_line += ch;
        }
        uint32_t linear_ip = tb.dbg_cs_base + tb.dbg_eip;
        if (!saw_boot_sector && linear_ip >= 0x7c00 && linear_ip < 0x7e00) {
            saw_boot_sector = true;
            std::cout << "BOOT_SECTOR cycle=" << cycle << "\n";
        }
        if (cycle && cycle % 1000000 == 0)
            std::cout << "PROGRESS cycle=" << cycle << " cs=" << std::hex << tb.dbg_cs
                      << " eip=" << tb.dbg_eip << std::dec << "\n";
        if (console_period && (cycle+1) % console_period == 0)
            pc_dump_console(cycle+1);
        if (tb.dbg_post_code != previous_post) {
            previous_post = tb.dbg_post_code;
            std::cout << "POST cycle=" << cycle << " code=" << std::hex << previous_post << std::dec << "\n";
        }
        for (auto& event : key_events) {
            if (!event.second.empty() && tb.dbg_post_code == event.first) {
                keyboard.insert(keyboard.end(), event.second.begin(), event.second.end());
                event.second.clear();
                std::cout << "KEYBOARD_SCRIPT cycle=" << cycle << "\n";
            }
        }
        for (auto& event : cycle_keys) {
            if (!event.second.empty() && cycle == event.first) {
                keyboard.insert(keyboard.end(), event.second.begin(), event.second.end());
                event.second.clear();
                std::cout << "KEYBOARD_SCRIPT cycle=" << cycle << "\n";
            }
        }
        if (stop_post >= 0 && tb.dbg_post_code == stop_post) {
            ++finish_wait;
        } else finish_wait = 0;
        if (!checkpoint.empty() && cycle+1 == checkpoint_at) save_checkpoint(cycle+1);
        if (cycle+1 == perf_start) { perf_begin = perf_sample(); perf_open = true; }
        if (cycle+1 == perf_end && perf_open) perf_report(cycle+1);
        if (cycle+1 >= next_snapshot) {
            ArchState arch;
            if (cosim_host_snapshot_ready(arch)) {
                save_snapshot(cycle+1, arch);
                next_snapshot = snapshot_every ? cycle+1+snapshot_every : UINT64_MAX;
            }
        }
        if (stop_post >= 0 && finish_wait == settle_cycles) break;
#ifdef Z86_SDL
        if (sdl && (cycle % 20000) == 0) {
            poll_sdl();
            if (quit) { std::cout << "SDL_QUIT cycle=" << cycle << "\n"; break; }
        }
#endif
    }
    std::cout << "PC_STOP cycles=" << cycle << " bios_loaded=" << unsigned(tb.debug_bios_loaded_o)
              << " cs=" << std::hex << tb.dbg_cs << " eip=" << tb.dbg_eip << std::dec << "\n";
    pc_dump_console(cycle);
#ifdef Z86_SDL
    if (sdl && !screenshot.empty()) {
        // Last completed frame as binary PPM, for checking the window headlessly.
        std::ofstream ppm(screenshot, std::ios::binary);
        ppm << "P6\n" << res_x << " " << res_y << "\n255\n";
        for (int y = 0; y < res_y; y++)
            for (int x = 0; x < res_x; x++) {
                uint32_t p = present[y * H_RES + x];
                const char rgb[3] = {char(p >> 24), char(p >> 16), char(p >> 8)};
                ppm.write(rgb, 3);
            }
        std::cout << "SCREENSHOT " << screenshot << " " << res_x << "x" << res_y << "\n";
    }
    if (sdl) {
        SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
#endif
    if (perf_open) perf_report(cycle);
    if (cosim) cosim_host_report();
    tb.final();
    if (cosim_host_stopped()) return 4;
    return context.gotFinish() ? 3 : (stop_post >= 0 && finish_wait != settle_cycles ? 2 : 0);
}
