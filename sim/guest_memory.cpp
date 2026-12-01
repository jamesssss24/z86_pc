// Guest RAM in either memory model (see guest_memory.h).
#include "guest_memory.h"

#include "Vz86_pc_sim.h"
#include "Vz86_pc_sim_z86_pc_sim.h"
#include "Vz86_pc_sim__Dpi.h"
#include "svdpi.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace {
Vz86_pc_sim* g_tb = nullptr;

#ifdef Z86_KV260_MEMORY
// 16 MiB of guest DDR at offset 0, and the packed-VGA window at 0x0f800000.
constexpr uint32_t kFbBase = 0x0f800000;
std::vector<uint8_t> g_ddr(16u << 20), g_fb(4u << 20);

uint8_t* ddr_byte(uint32_t address) {
    if (address < g_ddr.size()) return &g_ddr[address];
    if (address >= kFbBase && address - kFbBase < g_fb.size()) return &g_fb[address - kFbBase];
    return nullptr;
}
#endif
}  // namespace

#ifdef Z86_KV260_MEMORY
// z486 XL's DDR model (kv260_memory.sv) reads and writes physical DDR
// through these, after its configured latency.
extern "C" unsigned int kv260_memory_read(unsigned int address) {
    uint32_t value = 0;
    for (unsigned b = 0; b < 4; b++)
        if (const uint8_t* p = ddr_byte(address + b)) value |= uint32_t(*p) << (8 * b);
    return value;
}

extern "C" void kv260_memory_write(unsigned int address, unsigned int data, unsigned int mask) {
    for (unsigned b = 0; b < 4; b++)
        if (mask & (1u << b))
            if (uint8_t* p = ddr_byte(address + b)) *p = uint8_t(data >> (8 * b));
}
#endif

void guest_memory_init(Vz86_pc_sim* tb) { g_tb = tb; }

bool guest_memory_kv260() {
#ifdef Z86_KV260_MEMORY
    return true;
#else
    return false;
#endif
}

void guest_memory_copy(uint8_t* out, size_t bytes) {
#ifdef Z86_KV260_MEMORY
    const svScope scope = svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu.cpu.backside.bbl.cache");
    if (!scope) throw std::runtime_error("KV260 L2 probe scope missing");
    const svScope previous = svSetScope(scope);
    bytes = std::min(bytes, g_ddr.size());
    for (size_t a = 0; a < bytes; a += 4) {
        unsigned int word;
        if (!z86_l2_probe(uint32_t(a), &word)) memcpy(&word, &g_ddr[a], 4);
        memcpy(out + a, &word, std::min<size_t>(4, bytes - a));
    }
    svSetScope(previous);
#else
    auto& mem = g_tb->z86_pc_sim->simulated_de10_guest_memory__DOT__memory__DOT__mem;
    for (size_t a = 0; a + 1 < bytes; a += 2) {
        const uint16_t w = mem[a >> 1];
        out[a] = w & 0xFF;
        out[a + 1] = w >> 8;
    }
#endif
}

void guest_memory_load(const uint8_t* data, size_t bytes) {
#ifdef Z86_KV260_MEMORY
    for (size_t a = 0; a < std::min(bytes, g_ddr.size()); a++)
        if (a < 0xA0000 || a >= 0xC0000) g_ddr[a] = data[a];
#else
    auto& mem = g_tb->z86_pc_sim->simulated_de10_guest_memory__DOT__memory__DOT__mem;
    for (size_t a = 0; a + 1 < bytes; a += 2) {
        if (a >= 0xA0000 && a < 0xC0000) continue;
        mem[a >> 1] = uint16_t(data[a] | (data[a + 1] << 8));
    }
#endif
}

void guest_memory_stage_roms(const std::vector<uint8_t>& staging) {
#ifdef Z86_KV260_MEMORY
    // As z486 XL's stage_roms_to_ddr: RAM zero, A0000-FFFFF FFh except the
    // VGA window and CE000-CFFFF, then the ROM images.
    std::fill(g_ddr.begin(), g_ddr.end(), 0);
    std::copy(staging.begin() + 0xC0000, staging.begin() + 0x100000, g_ddr.begin() + 0xC0000);
    std::fill(g_ddr.begin() + 0xCE000, g_ddr.begin() + 0xD0000, 0);
#else
    (void)staging;
#endif
}
