// Portable snapshots of the PC: the platform by name (snapshot.h), guest RAM
// as a keyframe plus page differences, and z86's architectural state (Real
// Mode, Protected Mode, VM86, Paging & x87), which a CPU built from different
// RTL loads through its init port while fresh from reset. Restoring needs no
// reference; --cosim also resumes the 86Box reference from the snapshot.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class Vz86_pc_sim;

// z86's architectural state (Real Mode, Protected Mode, VM86, Paging & x87):
// what z86's init port + Z86_SIM_ARCH_LOAD hooks load.
struct ArchSegDesc {
    uint16_t selector = 0;
    uint32_t base = 0;
    uint32_t limit = 0xFFFF;
    uint16_t access = 0x0093;
};

struct ArchState {
    uint32_t gpr[8] = {};       // EAX ECX EDX EBX ESP EBP ESI EDI
    uint32_t eip = 0, eflags = 2, cr0 = 0x60000010;
    uint16_t seg[6] = {};       // ES CS SS DS FS GS
    bool     extended = false;  // true when full PM/paging/x87 fields below are populated
    uint32_t cr2 = 0, cr3 = 0, cr4 = 0;
    uint32_t dr6 = 0xFFFF0FF0u, dr7 = 0x00000400u;
    uint32_t gdtr_base = 0, gdtr_limit = 0xFFFF;
    uint32_t idtr_base = 0, idtr_limit = 0x03FF;
    ArchSegDesc seg_desc[8];    // ES CS SS DS FS GS TR LDTR
    uint8_t  cpl = 0;
    uint16_t fcw = 0x037F, fsw = 0, ftw = 0xFFFF;
    uint64_t fp_signif[8] = {};
    uint16_t fp_sign_exp[8] = {};
};

bool portable_save_arch(const std::string& path, const ArchState& arch);
bool portable_load_arch(const std::string& path, ArchState& arch);

// Guest RAM: a keyframe (the whole RAM) in keydir, shared between snapshots,
// and in dir the 4 KB pages that differ from it. A new keyframe is written
// when a quarter of the pages differ or after 32 snapshots.
bool portable_save_ram(const uint8_t* ram, size_t bytes, const std::string& dir,
                       const std::string& keydir, uint64_t cycle, std::string& key_name);
bool portable_load_ram(const std::string& dir, std::vector<uint8_t>& ram);

// The simulated PC: guest RAM into its memory model (guest_memory.h;
// A0000-BFFFF belongs to the VGA and is left alone), and the architectural
// state into z86, which applies it on its first clock out of reset.
void portable_ram_to_sdram(Vz86_pc_sim* tb, const uint8_t* ram, size_t bytes);
size_t portable_compare_sdram(Vz86_pc_sim* tb, const uint8_t* ram, size_t bytes);
void portable_load_cpu(const ArchState& arch);

// The IDE emulation's serialized state (the pinned HpsIde::save) holds the
// whole disk image as a length-prefixed block. A snapshot keeps the stream
// around it and the 512-byte sectors that differ from the base image file.
bool portable_pack_ide(const std::string& stream, const std::vector<uint8_t>& base, std::string& packed);
bool portable_unpack_ide(const std::string& packed, const std::vector<uint8_t>& base, std::string& stream);
std::string portable_sha256(const std::string& path);
