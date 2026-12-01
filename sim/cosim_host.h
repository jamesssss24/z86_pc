// Full-system co-simulation of z86 against 86Box's CPU core (--cosim).
// The reference library is built from sim/cosim
// (COSIM_DIR); rtl/cosim.sv supplies z86's taps by DPI.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

class Vz86_pc_sim;

// Before the first clock; ram_mb as the guest sees it. cycle is the main
// loop's clock counter, for messages.
void cosim_host_enable(Vz86_pc_sim* tb, unsigned ram_mb, const uint64_t* cycle);
// True once a divergence or a z86 stop has been reported.
bool cosim_host_stopped();
void cosim_host_report();

// Portable snapshots (portable.h). Ready between clocks when z86 and the
// reference agree at an instruction boundary with nothing in flight: every
// record checked, no read, INTA vector or I/O/device data outstanding, every
// write matched, no HLT or interrupt shadow (what z86's init port +
// Z86_SIM_ARCH_LOAD hooks load). arch receives that state.
struct ArchState;
bool cosim_host_snapshot_ready(ArchState& arch);
// The reference's RAM (architectural: z86's retired stores included).
const uint8_t* cosim_host_ram(size_t& bytes);
// The reference without RAM, and the host's counters.
bool cosim_host_save_reference(const std::string& path);
// Resume from a snapshot: the reference, RAM as restored, and the counters.
// z86's coming reset release is the restored CPU starting, not a reset.
bool cosim_host_load_reference(const std::string& path, const uint8_t* ram, size_t bytes);
