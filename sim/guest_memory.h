// Guest RAM as the CPU sees it, for co-simulation and portable snapshots.
// Two memory models (Makefile MEMORY):
//   de10   the SDRAM model and its array;
//   kv260  ZynqMP board memory path (Z86_KV260_MEMORY): the write-back L2
//          and DDR bridge RTL in front of a DDR array served here through
//          kv260_memory_read/write. Reads go through the L2's coherent probe,
//          because DDR does not hold dirty lines yet.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

class Vz86_pc_sim;

void guest_memory_init(Vz86_pc_sim* tb);
bool guest_memory_kv260();
// The first bytes of guest RAM, coherently.
void guest_memory_copy(uint8_t* out, size_t bytes);
// Writes the backing RAM directly, leaving A0000-BFFFF (the VGA's) alone. The
// L2 must hold no newer line: after a reset, or a restore whose L2 state is
// consistent with this RAM.
void guest_memory_load(const uint8_t* data, size_t bytes);
// KV260: stage boot ROMs into DDR. staging is the physical first megabyte
// with the ROMs in C0000-FFFFF.
void guest_memory_stage_roms(const std::vector<uint8_t>& staging);
