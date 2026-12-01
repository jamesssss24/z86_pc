// Portable snapshots (see portable.h). The RAM keyframe/difference format is
// z486_MiSTer/verilator/cosim_host.cpp's.
#include "portable.h"

#include "Vz86_pc_sim.h"
#include "Vz86_pc_sim_z86_pc_sim.h"
#include "Vz86_pc_sim__Dpi.h"
#include "svdpi.h"
#include "zfile.h"
#include "guest_memory.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
constexpr uint32_t kRamDiffMagic = 0x46445241;  // ARDF
constexpr size_t kPage = 4096;
std::vector<uint8_t> g_key_ram;
std::string g_key_name;
unsigned g_key_uses = 0;

template <typename T> bool put(FILE* f, const T& v) { return fwrite(&v, sizeof(v), 1, f) == 1; }
template <typename T> bool get(FILE* f, T& v) { return fread(&v, sizeof(v), 1, f) == 1; }

const char* const kGpr[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
const char* const kSeg[6] = { "es", "cs", "ss", "ds", "fs", "gs" };
const char* const kSegExt[8] = { "es", "cs", "ss", "ds", "fs", "gs", "tr", "ldtr" };
// LSEG indices in z86_pkg.sv: ES..GS = 8..13, TR = 15, LDTR = 7, GDTR = 6, IDTR = 14.
const unsigned kSegLseg[8] = { 8, 9, 10, 11, 12, 13, 15, 7 };
}  // namespace

bool portable_save_arch(const std::string& path, const ArchState& a) {
    std::ofstream out(path);
    char line[512];
    for (int i = 0; i < 8; i++) {
        snprintf(line, sizeof(line), "%s %08x\n", kGpr[i], a.gpr[i]);
        out << line;
    }
    for (int i = 0; i < 6; i++) {
        snprintf(line, sizeof(line), "%s %04x\n", kSeg[i], a.seg[i]);
        out << line;
    }
    snprintf(line, sizeof(line), "eip %08x\neflags %08x\ncr0 %08x\n", a.eip, a.eflags, a.cr0);
    out << line;
    if (a.extended) {
        snprintf(line, sizeof(line),
                 "ext 1\ncr2 %08x\ncr3 %08x\ncr4 %08x\ndr6 %08x\ndr7 %08x\n"
                 "gdtr_base %08x\ngdtr_limit %08x\nidtr_base %08x\nidtr_limit %08x\ncpl %x\n",
                 a.cr2, a.cr3, a.cr4, a.dr6, a.dr7,
                 a.gdtr_base, a.gdtr_limit, a.idtr_base, a.idtr_limit, unsigned(a.cpl));
        out << line;
        for (int i = 0; i < 8; i++) {
            snprintf(line, sizeof(line), "seg_%s %04x %08x %08x %04x\n",
                     kSegExt[i], a.seg_desc[i].selector, a.seg_desc[i].base,
                     a.seg_desc[i].limit, a.seg_desc[i].access);
            out << line;
        }
        snprintf(line, sizeof(line), "fcw %04x\nfsw %04x\nftw %04x\n", a.fcw, a.fsw, a.ftw);
        out << line;
        for (int p = 0; p < 8; p++) {
            snprintf(line, sizeof(line), "fp%d %08x %08x %04x\n", p,
                     uint32_t(a.fp_signif[p] & 0xFFFFFFFFu),
                     uint32_t(a.fp_signif[p] >> 32),
                     unsigned(a.fp_sign_exp[p]));
            out << line;
        }
    }
    return bool(out);
}

bool portable_load_arch(const std::string& path, ArchState& a) {
    a = ArchState{};
    std::ifstream in(path);
    std::string key;
    unsigned seen = 0;
    while (in >> key) {
        if (key.rfind("seg_", 0) == 0) {
            uint32_t sel = 0, base = 0, limit = 0, acc = 0;
            if (!(in >> std::hex >> sel >> base >> limit >> acc)) return false;
            const std::string name = key.substr(4);
            for (int i = 0; i < 8; i++) {
                if (name == kSegExt[i]) {
                    a.seg_desc[i] = { uint16_t(sel), base, limit, uint16_t(acc) };
                    a.extended = true;
                }
            }
            continue;
        }
        if (key.size() == 3 && key[0] == 'f' && key[1] == 'p' && key[2] >= '0' && key[2] <= '7') {
            uint32_t lo = 0, hi = 0, se = 0;
            if (!(in >> std::hex >> lo >> hi >> se)) return false;
            const int p = key[2] - '0';
            a.fp_signif[p] = uint64_t(lo) | (uint64_t(hi) << 32);
            a.fp_sign_exp[p] = uint16_t(se);
            a.extended = true;
            continue;
        }
        uint32_t value = 0;
        if (!(in >> std::hex >> value)) return false;
        for (int i = 0; i < 8; i++) if (key == kGpr[i]) { a.gpr[i] = value; seen |= 1u << i; }
        for (int i = 0; i < 6; i++) if (key == kSeg[i]) { a.seg[i] = uint16_t(value); seen |= 1u << (8 + i); }
        if (key == "eip") { a.eip = value; seen |= 1u << 14; }
        else if (key == "eflags") { a.eflags = value; seen |= 1u << 15; }
        else if (key == "cr0") { a.cr0 = value; seen |= 1u << 16; }
        else if (key == "ext") { a.extended = (value != 0); }
        else if (key == "cr2") { a.cr2 = value; }
        else if (key == "cr3") { a.cr3 = value; }
        else if (key == "cr4") { a.cr4 = value; }
        else if (key == "dr6") { a.dr6 = value; }
        else if (key == "dr7") { a.dr7 = value; }
        else if (key == "gdtr_base") { a.gdtr_base = value; }
        else if (key == "gdtr_limit") { a.gdtr_limit = value; }
        else if (key == "idtr_base") { a.idtr_base = value; }
        else if (key == "idtr_limit") { a.idtr_limit = value; }
        else if (key == "cpl") { a.cpl = uint8_t(value & 3u); }
        else if (key == "fcw") { a.fcw = uint16_t(value); }
        else if (key == "fsw") { a.fsw = uint16_t(value); }
        else if (key == "ftw") { a.ftw = uint16_t(value); }
    }
    return seen == (1u << 17) - 1;
}

bool portable_save_ram(const uint8_t* ram, size_t bytes, const std::string& dir,
                       const std::string& keydir, uint64_t cycle, std::string& key_name) {
    const size_t pages = bytes / kPage;
    std::vector<uint32_t> diff;
    if (g_key_ram.size() == bytes) {
        for (size_t p = 0; p < pages; p++)
            if (memcmp(ram + p * kPage, g_key_ram.data() + p * kPage, kPage)) diff.push_back(uint32_t(p));
    }
    bool ok = true;
    if (g_key_ram.size() != bytes || diff.size() > pages / 4 || g_key_uses >= 32) {
        char name[64];
        snprintf(name, sizeof(name), "key_%016llu.ram.zst", (unsigned long long)cycle);
        std::filesystem::create_directories(keydir);
        const std::string kpath = keydir + "/" + name;
        FILE* k = zfile_open_write(kpath);
        if (!k) return false;
        ok = fwrite(ram, 1, bytes, k) == bytes;
        ok = zfile_close(k, kpath) && ok;
        g_key_ram.assign(ram, ram + bytes);
        g_key_name = name;
        g_key_uses = 0;
        diff.clear();
    }
    g_key_uses++;
    key_name = g_key_name;
    const std::string dpath = dir + "/ram.diff.zst";
    FILE* d = zfile_open_write(dpath);
    if (!d) return false;
    const uint32_t n = uint32_t(diff.size()), len = uint32_t(g_key_name.size());
    ok = put(d, kRamDiffMagic) && put(d, uint64_t(bytes)) && put(d, len) &&
         fwrite(g_key_name.data(), 1, len, d) == len && put(d, n) && ok;
    for (uint32_t p : diff)
        ok = put(d, p) && fwrite(ram + size_t(p) * kPage, 1, kPage, d) == kPage && ok;
    ok = zfile_close(d, dpath) && ok;
    printf("snapshot: RAM = %s + %u pages\n", g_key_name.c_str(), n);
    return ok;
}

bool portable_load_ram(const std::string& dir, std::vector<uint8_t>& ram) {
    const std::string dpath = dir + "/ram.diff.zst";
    FILE* d = zfile_open_read(dpath);
    if (!d) return false;
    uint32_t magic = 0, len = 0, n = 0;
    uint64_t bytes = 0;
    std::string key;
    bool ok = get(d, magic) && magic == kRamDiffMagic && get(d, bytes) && bytes <= (1ull << 30) && get(d, len);
    if (ok) {
        key.resize(len);
        ok = fread(&key[0], 1, len, d) == len && get(d, n);
    }
    const std::string kpath = (std::filesystem::path(dir).parent_path() / "keys" / key).string();
    FILE* k = ok ? zfile_open_read(kpath) : nullptr;
    ram.assign(ok ? bytes : 0, 0);
    ok = k && fread(ram.data(), 1, bytes, k) == bytes && ok;
    if (k) zfile_close(k, kpath);
    for (uint32_t i = 0; ok && i < n; i++) {
        uint32_t p = 0;
        ok = get(d, p) && size_t(p) * kPage < bytes &&
             fread(ram.data() + size_t(p) * kPage, 1, kPage, d) == kPage;
    }
    zfile_close(d, dpath);
    if (ok) printf("snapshot: RAM = %s + %u pages\n", key.c_str(), n);
    return ok;
}

void portable_ram_to_sdram(Vz86_pc_sim* tb, const uint8_t* ram, size_t bytes) {
    (void)tb;
    guest_memory_load(ram, bytes);
}

size_t portable_compare_sdram(Vz86_pc_sim* tb, const uint8_t* ram, size_t bytes) {
    (void)tb;
    std::vector<uint8_t> current(bytes);
    guest_memory_copy(current.data(), bytes);
    size_t diffs = 0;
    for (size_t a = 0; a < bytes; a++) {
        if (a >= 0xA0000 && a < 0xC0000) continue;
        if (current[a] != ram[a] && diffs++ < 8)
            printf("snapshot: RAM %08zx: architectural %02x, guest memory %02x\n", a, ram[a], current[a]);
    }
    return diffs;
}

void portable_load_cpu(const ArchState& a) {
    const svScope scope = svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu");
    if (!scope) throw std::runtime_error("z86 architectural-load scope missing (build without Z86_SIM_ARCH_LOAD?)");
    const svScope previous = svSetScope(scope);
    z86_sim_arch_load(a.eip, a.eflags, a.cr0, a.gpr[0], a.gpr[1], a.gpr[2], a.gpr[3], a.gpr[4], a.gpr[5],
                      a.gpr[6], a.gpr[7], a.seg[0], a.seg[1], a.seg[2], a.seg[3], a.seg[4], a.seg[5]);
    if (a.extended) {
        auto need_scope = [](const char* name) {
            const svScope s = svGetScopeFromName(name);
            if (!s) throw std::runtime_error(std::string("z86 extended arch-load scope missing: ") + name);
            svSetScope(s);
        };
        need_scope("TOP.z86_pc_sim.system_i.z86_cpu.cpu.cpu.agu.segment_unit.segment_file");
        z86_sim_seg_clear();
        for (int i = 0; i < 8; i++) {
            z86_sim_seg_load(kSegLseg[i], a.seg_desc[i].selector, a.seg_desc[i].base,
                             a.seg_desc[i].limit, a.seg_desc[i].access);
        }
        z86_sim_seg_load(6, 0, a.gdtr_base, a.gdtr_limit, 0x0082);
        z86_sim_seg_load(14, 0, a.idtr_base, a.idtr_limit, 0x0082);
        z86_sim_cpl_commit(a.cpl);

        need_scope("TOP.z86_pc_sim.system_i.z86_cpu.cpu.cpu.ieu.control_registers");
        z86_sim_cr_load(a.cr2, a.cr3, a.cr4, a.dr6, a.dr7);

        need_scope("TOP.z86_pc_sim.system_i.z86_cpu.cpu.cpu.reorder_buffer.committed_fp_state");
        z86_sim_fp_state_load(a.fcw, a.fsw);

        unsigned occ = 0;
        for (int p = 0; p < 8; p++)
            if (((a.ftw >> (2 * p)) & 3u) != 3u) occ |= 1u << p;
        need_scope("TOP.z86_pc_sim.system_i.z86_cpu.cpu.cpu.fp_rename_maps");
        z86_sim_fp_rat_load((a.fsw >> 11) & 7u, occ);

        need_scope("TOP.z86_pc_sim.system_i.z86_cpu.cpu.cpu.reorder_buffer.committed_registers");
        z86_sim_fp_reg_clear();
        for (int p = 0; p < 8; p++) {
            z86_sim_fp_reg_load(p, (occ >> p) & 1u,
                                uint32_t(a.fp_signif[p] & 0xFFFFFFFFu),
                                uint32_t(a.fp_signif[p] >> 32),
                                a.fp_sign_exp[p]);
        }
        z86_sim_fp_reg_commit();
    }
    svSetScope(previous);
    printf("snapshot: z86 loads %04x:%08x EFLAGS %08x CR0 %08x CR3 %08x CPL %u (ext=%d)\n",
           a.seg[1], a.eip, a.eflags, a.cr0, a.cr3, unsigned(a.cpl), int(a.extended));
}

namespace {
constexpr uint32_t kIdeMagic = 0x4b445a49;  // IZDK
constexpr size_t kSector = 512;

// The image block: its 64-bit length, equal to the base image's size, then
// those bytes. The first such length in the stream is the image's.
bool find_image(const std::string& stream, uint64_t size, size_t& offset) {
    for (size_t p = 0; p + 8 + size <= stream.size(); p++) {
        uint64_t v;
        memcpy(&v, stream.data() + p, 8);
        if (v == size) { offset = p + 8; return true; }
    }
    return false;
}
}  // namespace

bool portable_pack_ide(const std::string& stream, const std::vector<uint8_t>& base, std::string& packed) {
    size_t offset;
    if (base.empty() || !find_image(stream, base.size(), offset)) return false;
    std::vector<uint32_t> sectors;
    for (size_t s = 0; s * kSector < base.size(); s++)
        if (memcmp(stream.data() + offset + s * kSector, base.data() + s * kSector, kSector))
            sectors.push_back(uint32_t(s));
    auto put_u64 = [&](uint64_t v) { packed.append(reinterpret_cast<const char*>(&v), 8); };
    packed.clear();
    put_u64(kIdeMagic);
    put_u64(offset);
    put_u64(base.size());
    packed.append(stream, 0, offset);
    put_u64(stream.size() - offset - base.size());
    packed.append(stream, offset + base.size(), std::string::npos);
    put_u64(sectors.size());
    for (uint32_t s : sectors) {
        put_u64(s);
        packed.append(stream, offset + s * kSector, kSector);
    }
    printf("snapshot: disk = base image + %zu changed sectors\n", sectors.size());
    return true;
}

bool portable_unpack_ide(const std::string& packed, const std::vector<uint8_t>& base, std::string& stream) {
    size_t at = 0;
    auto get_u64 = [&](uint64_t& v) {
        if (at + 8 > packed.size()) return false;
        memcpy(&v, packed.data() + at, 8);
        at += 8;
        return true;
    };
    uint64_t magic, offset, size, tail, count;
    if (!get_u64(magic) || magic != kIdeMagic || !get_u64(offset) || !get_u64(size) || size != base.size() ||
        at + offset > packed.size())
        return false;
    stream.assign(packed, at, offset);
    at += offset;
    stream.append(reinterpret_cast<const char*>(base.data()), base.size());
    if (!get_u64(tail) || at + tail > packed.size()) return false;
    stream.append(packed, at, tail);
    at += tail;
    if (!get_u64(count)) return false;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t s;
        if (!get_u64(s) || (s + 1) * kSector > size || at + kSector > packed.size()) return false;
        memcpy(&stream[offset + s * kSector], packed.data() + at, kSector);
        at += kSector;
    }
    return at == packed.size();
}

std::string portable_sha256(const std::string& path) {
    FILE* f = popen(("sha256sum " + zfile_quote(path)).c_str(), "r");
    char hash[65] = {};
    const bool ok = f && fscanf(f, "%64s", hash) == 1;
    if (f) pclose(f);
    return ok ? hash : "";
}
