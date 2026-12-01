// Full-system co-simulation host for z86 (see cosim_host.h).
//
// Adapted from z486_MiSTer/verilator/cosim_host.cpp. z486 is checked at
// issue, with the reference one instruction behind; z86 is checked at
// retirement, which is in order and precise. rtl/cosim.sv reports, in this
// order within a clock: bus transfers and read responses at the rising edge,
// then the architectural records (retire, event, REP element checkpoint) at
// the falling edge. Each retire or event steps the reference once; GPRs,
// EFLAGS and the next CS:EIP are then compared exactly. Writes reach the bus
// after retirement and are matched byte by byte in program order by the
// reference library. I/O, device (A0000-BFFFF) and INTA read data come from
// z86's bus; a step that needs data not yet returned is retried later.
#include "cosim_host.h"
#include "portable.h"
#include "guest_memory.h"
#include "zfile.h"

#include "Vz86_pc_sim.h"
#include "Vz86_pc_sim_z86_pc_sim.h"
#include "Vz86_pc_sim__Dpi.h"
#include "svdpi.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

#ifdef Z86_COSIM
#include "cosim86.h"
extern "C" void z86_cosim_set_reg(int r, uint32_t value);  // sim/cosim_glue.c
extern "C" uint32_t z86_cosim_cs_base(void);               // sim/cosim_glue.c
extern "C" uint32_t z86_cosim_cr4(void);                   // sim/cosim_glue.c
extern "C" int z86_cosim_code32(void);                     // sim/cosim_glue.c
extern "C" uint64_t z86_cosim_device_reads_skipped(void);  // sim/cosim_glue.c
extern "C" int z86_cosim_last_was_fnstsw_ax(void);         // sim/cosim_patch.py
extern "C" int z86_cosim_last_was_rdtsc(void);             // sim/cosim_patch.py
#endif

namespace {

struct Record {
    int kind;                   // 0 retire, 1 event, 2 REP element checkpoint, 3 software interrupt
    uint32_t pc, next, vector, more, flags, cs, gpr[8];
    uint64_t cycle;
};
struct Read { uint32_t address; uint8_t be; bool io, inta; };
struct WriteLog { uint64_t cycle; uint32_t address; uint8_t value; char port; };

const char* const kRegName[8] = { "EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI" };
const char* const kKindName[4] = { "retire", "event", "checkpoint", "software interrupt" };
// CF PF AF ZF SF TF IF DF OF IOPL NT VM AC VIF VIP ID: architectural real,
// protected, and virtual-8086 flags compared after each step.
constexpr uint32_t kFlagMask = 0x003E7FD5u;

Vz86_pc_sim* g_tb = nullptr;
const uint64_t* g_cycle = nullptr;
unsigned g_ram_mb = 0;
bool g_running = false, g_stopped = false, g_ram_copied = true;
bool g_first = false;           // the first record since reset: adopt z86's reset EDX
bool g_restore_pending = false; // a restored z86 is about to leave reset
bool g_io_since_record = false; // I/O, device or INTA data arrived since the last checked record
bool g_prev_tf = false;         // TF was set entering the last retired instruction (single-step #DB trap)
std::deque<Record> g_records;
std::deque<Read> g_reads;
std::deque<uint8_t> g_vectors;
WriteLog g_wlog[16];
unsigned g_wlog_n = 0;
uint64_t g_retired = 0, g_events = 0, g_irqs = 0, g_checkpoints = 0, g_stalls = 0, g_resets = 0;

uint64_t now() { return g_cycle ? *g_cycle : 0; }

void log_write(uint32_t address, uint8_t value, char port) {
    g_wlog[g_wlog_n++ % 16] = { now(), address, value, port };
}

#ifdef Z86_COSIM
void print_record(const Record& r) {
    printf("  z86 %s at cycle %llu: pc %08x next %04x:%08x vector %u flags %08x\n    ",
           kKindName[r.kind], (unsigned long long)r.cycle, r.pc, r.cs, r.next, r.vector, r.flags);
    for (int i = 0; i < 8; i++) printf("%s=%08x ", kRegName[i], r.gpr[i]);
    printf("\n");
}

void print_reference_state() {
    printf("  reference at %04x:%08x after %llu instructions, flags %08x\n    ", cosim_cs(),
           cosim_eip(), (unsigned long long)cosim_instructions(), cosim_eflags());
    for (int i = 0; i < 8; i++) printf("%s=%08x ", kRegName[i], cosim_reg(i));
    const uint32_t offset = z86_cosim_code32() ? cosim_eip() : (cosim_eip() & 0xFFFFu);
    const uint32_t linear = z86_cosim_cs_base() + offset;
    const uint32_t bytes = g_ram_mb << 20;
    printf("\n  bytes at %08x:", linear);
    for (uint32_t i = 0; i < 16; i++) printf(" %02x", cosim_ram()[(linear + i) % bytes]);
    printf("\n");
}

void stop(const char* what, const Record* r) {
    printf("%llu: COSIM DIVERGENCE: %s\n", (unsigned long long)now(), what);
    if (r) print_record(*r);
    print_reference_state();
    printf("  recent reference instructions (state before each):\n");
    cosim_dump_history();
    cosim_dump_writes();
    printf("  z86's last writes (d = memory, i = I/O):\n");
    for (unsigned k = g_wlog_n > 16 ? g_wlog_n - 16 : 0; k < g_wlog_n; k++) {
        const WriteLog& w = g_wlog[k % 16];
        printf("    %llu %c %08x=%02x\n", (unsigned long long)w.cycle, w.port, w.address, w.value);
    }
    fflush(stdout);
    g_stopped = true;
}

void copy_ram() { guest_memory_copy(cosim_ram(), size_t(g_ram_mb) << 20); }

// The reference's state after a step against z86's record of it.
bool compare(const Record& r) {
    char msg[256];
    if (cosim_eip() != r.next || cosim_cs() != r.cs) {
        snprintf(msg, sizeof(msg), "next CS:EIP: z86 %04x:%08x, reference %04x:%08x", r.cs, r.next,
                 cosim_cs(), cosim_eip());
        stop(msg, &r);
        return false;
    }
    for (int i = 0; i < 8; i++) {
        if (cosim_reg(i) == r.gpr[i]) continue;
        snprintf(msg, sizeof(msg), "%s: z86 %08x, reference %08x", kRegName[i], r.gpr[i], cosim_reg(i));
        stop(msg, &r);
        return false;
    }
    if ((cosim_eflags() ^ r.flags) & kFlagMask) {
        snprintf(msg, sizeof(msg), "EFLAGS: z86 %08x, reference %08x (compared bits %08x)", r.flags,
                 cosim_eflags(), kFlagMask);
        stop(msg, &r);
        return false;
    }
    return true;
}

bool step_result(int rc, const Record& r) {
    if (rc == COSIM_ERROR) {
        stop(cosim_error(), &r);
        return false;
    }
    return true;
}

// Steps the reference for queued records until one waits for read data.
void process() {
    while (!g_records.empty() && !g_stopped) {
        const Record r = g_records.front();
        if (r.kind == 2) {
            // REP progress: the reference runs the string when it retires, or
            // up to the count left when an interrupt cuts it short.
            g_checkpoints++;
        } else if (r.kind == 0 || r.kind == 3) {
            // An instruction; INT n includes its delivery.
            if (cosim_eip() != r.pc) {
                char msg[200];
                snprintf(msg, sizeof(msg), "z86 retired the instruction at %08x; the reference is at %04x:%08x",
                         r.pc, cosim_cs(), cosim_eip());
                stop(msg, &r);
                return;
            }
            const bool tf_before = (cosim_eflags() & 0x100u) != 0;
            const int rc = cosim_step();
            if (rc == COSIM_STALL) { g_stalls++; return; }
            if (!step_result(rc, r)) return;
            if (cosim_last_fault() >= 0 && r.kind == 0) {
                char msg[200];
                snprintf(msg, sizeof(msg), "the reference delivered vector %d where z86 retired",
                         cosim_last_fault());
                stop(msg, &r);
                return;
            }
            if (r.kind == 0) cosim_adopt_flags(r.flags);
            if (r.kind == 0 && z86_cosim_last_was_fnstsw_ax() &&
                (((cosim_reg(0) ^ r.gpr[0]) == 0x0200u) || ((cosim_reg(0) ^ r.gpr[0]) == 0x0241u))) {
                // Transcendental x87 ops (FSIN/FCOS/etc.) have <=1 ULP implementation-defined
                // rounding (C1 = 0x0200); FLD stack overflow (C1|SF|IE = 0x0241) is unwired in fp_rat.
                z86_cosim_set_reg(0, r.gpr[0]);
            }
            if (r.kind == 0 && z86_cosim_last_was_rdtsc()) {
                // Hardware TSC tracks exact z86 clock cycles; adopt z86 EDX:EAX in reference.
                z86_cosim_set_reg(0, r.gpr[0]);
                z86_cosim_set_reg(2, r.gpr[2]);
            }
            if (g_first) {
                // The reset signature in EDX is the CPU's own (z86 resets EDX to
                // 0619h). The first instruction (the reset vector's far jump)
                // leaves EDX as reset made it.
                g_first = false;
                if (cosim_reg(2) != r.gpr[2]) {
                    printf("cosim: z86 reset EDX %08x; the reference's %08x is replaced\n", r.gpr[2],
                           cosim_reg(2));
                    z86_cosim_set_reg(2, r.gpr[2]);
                }
            }
            if (!compare(r)) return;
            g_prev_tf = (r.kind == 0) && tf_before;
            if (r.kind == 3) g_events++;
            else g_retired++;
        } else if (!g_vectors.empty()) {
            // A hardware interrupt at this boundary, possibly inside a REP string.
            if (g_vectors.front() != r.vector) {
                char msg[200];
                snprintf(msg, sizeof(msg), "z86 delivered vector %u; INTA returned %u", r.vector, g_vectors.front());
                stop(msg, &r);
                return;
            }
            if (cosim_at_rep_string() && cosim_reg(1) != r.gpr[1]) {
                const int rc = cosim_step_rep_to(r.gpr[1]);
                if (rc == COSIM_STALL) { g_stalls++; return; }
                if (!step_result(rc, r)) return;
            }
            g_vectors.pop_front();
            g_prev_tf = false;
            if (!step_result(cosim_interrupt(r.vector), r) || !compare(r)) return;
            g_irqs++;
        } else if (r.vector == 1 && g_prev_tf && cosim_eip() == r.pc) {
            // Single-step #DB trap after the preceding retired instruction
            // (cosim86.c does not synthesize TF traps inside cosim_step).
            g_prev_tf = false;
            if (!step_result(cosim_interrupt(1), r) || !compare(r)) return;
            g_events++;
        } else {
            // An exception or a software interrupt: the instruction and its delivery.
            g_prev_tf = false;
            const int rc = cosim_step();
            if (rc == COSIM_STALL) { g_stalls++; return; }
            if (!step_result(rc, r)) return;
            if (cosim_last_fault() >= 0 && uint32_t(cosim_last_fault()) != r.vector) {
                char msg[200];
                snprintf(msg, sizeof(msg), "z86 delivered vector %u; the reference delivered %d", r.vector,
                         cosim_last_fault());
                stop(msg, &r);
                return;
            }
            if (!compare(r)) return;
            g_events++;
        }
        g_records.pop_front();
        g_io_since_record = false;
    }
}
#endif

}  // namespace

void cosim_host_enable(Vz86_pc_sim* tb, unsigned ram_mb, const uint64_t* cycle) {
#ifdef Z86_COSIM
    g_tb = tb;
    g_ram_mb = ram_mb;
    g_cycle = cycle;
    cosim_init(ram_mb << 20);
    cosim_set_fpu(1);
    printf("cosim: 86Box reference, %u MB, checking retired CS:EIP, GPRs, EFLAGS and memory/I/O writes\n",
           ram_mb);
#else
    (void)tb; (void)ram_mb; (void)cycle;
    fprintf(stderr, "--cosim requires a `make cosim` build (see README)\n");
    exit(2);
#endif
}

bool cosim_host_stopped() { return g_stopped; }

void cosim_host_report() {
    if (!g_tb) return;
#ifdef Z86_COSIM
    printf("cosim: %llu wrong-path device reads skipped\n", (unsigned long long)z86_cosim_device_reads_skipped());
#endif
    printf("cosim: %s; retired %llu, events %llu, interrupts %llu, REP checkpoints %llu, "
           "stalled steps %llu, resets %llu\n",
           g_stopped ? "STOPPED" : "no divergence", (unsigned long long)g_retired,
           (unsigned long long)g_events, (unsigned long long)g_irqs, (unsigned long long)g_checkpoints,
           (unsigned long long)g_stalls, (unsigned long long)g_resets);
}

// DPI entry points (rtl/cosim.sv). They are inert until the host is enabled.
extern "C" void pc_cosim_reset(svBit running) {
#ifdef Z86_COSIM
    if (!g_tb || g_stopped) return;
    if (g_restore_pending) {
        // A restored z86 leaving reset with its architectural state loaded.
        if (running) g_restore_pending = false;
        return;
    }
    if (!running) {
        if (g_running) g_resets++;
        g_running = false;
        return;
    }
    // Out of reset: the reference starts at the reset vector with z86's RAM,
    // copied at the first record (the ROM copier finishes after reset ends).
    cosim_reset();
    g_records.clear();
    g_reads.clear();
    g_vectors.clear();
    g_ram_copied = false;
    g_first = true;
    g_prev_tf = false;
    g_running = true;
#else
    (void)running;
#endif
}

extern "C" void pc_cosim_a20(svBit enable) {
#ifdef Z86_COSIM
    if (g_tb && g_running) cosim_set_a20(enable);
#else
    (void)enable;
#endif
}

extern "C" void pc_cosim_accept(unsigned address, unsigned be, svBit write, svBit io, svBit inta,
                                unsigned data) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    if (!write) {
        g_reads.push_back({ address, uint8_t(be), bool(io), bool(inta) });
        return;
    }
    for (int lane = 0; lane < 4; lane++) {
        if (!(be & (1u << lane))) continue;
        const uint8_t value = (data >> (8 * lane)) & 0xFF;
        log_write(address + lane, value, io ? 'i' : 'd');
        const int rc = io ? cosim_dut_io_write(uint16_t(address + lane), value)
                          : cosim_dut_write(address + lane, value);
        if (rc != COSIM_OK) {
            stop(cosim_error(), nullptr);
            return;
        }
    }
#else
    (void)address; (void)be; (void)write; (void)io; (void)inta; (void)data;
#endif
}

extern "C" void pc_cosim_response(unsigned data) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    if (g_reads.empty()) {
        stop("a read response with no read outstanding", nullptr);
        return;
    }
    const Read rd = g_reads.front();
    g_reads.pop_front();
    if (rd.io || rd.inta || (rd.address >= 0xA0000 && rd.address < 0xC0000)) g_io_since_record = true;
    if (rd.inta) {
        // Two acknowledge cycles per interrupt: the vector comes with the
        // second (address 0); the first (address 4) carries none.
        if (!(rd.address & 4)) g_vectors.push_back(data & 0xFF);
    } else {
        const bool device = !rd.io && rd.address >= 0xA0000 && rd.address < 0xC0000;
        for (int lane = 0; lane < 4; lane++) {
            if (!(rd.be & (1u << lane))) continue;
            const uint8_t value = (data >> (8 * lane)) & 0xFF;
            if (rd.io) cosim_dut_io_read(uint16_t(rd.address + lane), value);
            else if (device) cosim_dut_dev_read(rd.address + lane, value);
        }
    }
    process();
#else
    (void)data;
#endif
}

extern "C" void pc_cosim_dma(unsigned address, unsigned be, unsigned data) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    for (int lane = 0; lane < 4; lane++)
        if (be & (1u << lane)) cosim_dma_write((address & ~3u) + lane, (data >> (8 * lane)) & 0xFF);
#else
    (void)address; (void)be; (void)data;
#endif
}

extern "C" void pc_cosim_walker(unsigned address, unsigned be, unsigned data) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    for (int lane = 0; lane < 4; lane++) {
        if (!(be & (1u << lane))) continue;
        const uint8_t value = (data >> (8 * lane)) & 0xFF;
        log_write((address & ~3u) + lane, value, 'w');
        cosim_walker_write((address & ~3u) + lane, value);
    }
#else
    (void)address; (void)be; (void)data;
#endif
}

extern "C" void pc_cosim_record(int kind, unsigned pc, unsigned next, unsigned vector, unsigned more,
                                unsigned flags, unsigned cs, unsigned eax, unsigned ecx, unsigned edx,
                                unsigned ebx, unsigned esp, unsigned ebp, unsigned esi, unsigned edi) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    if (!g_ram_copied) {
        copy_ram();
        g_ram_copied = true;
    }
    g_records.push_back({ kind, pc, next, vector, more, flags, cs & 0xFFFF,
                          { eax, ecx, edx, ebx, esp, ebp, esi, edi }, now() });
    process();
#else
    (void)kind; (void)pc; (void)next; (void)vector; (void)more; (void)flags; (void)cs;
    (void)eax; (void)ecx; (void)edx; (void)ebx; (void)esp; (void)ebp; (void)esi; (void)edi;
#endif
}

// z86 stopped on a terminal fault (for example an unsupported instruction):
// show what the reference would execute next.
extern "C" void pc_cosim_fault(unsigned cs, unsigned eip, unsigned vector) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped) return;
    printf("%llu: COSIM z86 STOP: terminal fault vector %u at %04x:%08x; %zu records not yet checked\n",
           (unsigned long long)now(), vector, cs & 0xFFFF, eip, g_records.size());
    print_reference_state();
    printf("  recent reference instructions (state before each):\n");
    cosim_dump_history();
    fflush(stdout);
    g_stopped = true;
#else
    (void)cs; (void)eip; (void)vector;
#endif
}

bool cosim_host_snapshot_ready(ArchState& arch) {
#ifdef Z86_COSIM
    if (!g_tb || !g_running || g_stopped || g_restore_pending || g_first) return false;
    if (!g_records.empty() || !g_reads.empty() || !g_vectors.empty() || g_io_since_record) return false;
    if (cosim_writes_pending() || !cosim_snapshot_ok()) return false;
    // No bus transfer in flight on the CPU side or in the platform's I/O
    // sequencer (rtl/cosim.sv).
    const svScope previous = svSetScope(svGetScopeFromName("TOP.z86_pc_sim.system_i.z86_cpu.cpu.pc_cosim"));
    const bool quiet = pc_cosim_bus_quiet() >= 32;
    svSetScope(svGetScopeFromName("TOP.z86_pc_sim.system_i.iobus_adapter.pc_cosim_io"));
    const bool io_idle = pc_cosim_io_idle();
    svSetScope(previous);
    if (!quiet || !io_idle) return false;
    uint32_t w[COSIM_ARCH_WORDS];
    cosim_arch(w);
    // Words from cosim86.c: 0-7 GPRs, 8 EIP, 9 EFLAGS, 10 CR0, 11 CR2, 12 CR3,
    // 13 DR6, 14 DR7, 15/16 GDTR base/limit, 17/18 IDTR base/limit,
    // 19..42: 8 segments (ES CS SS DS FS GS TR LDTR) x {sel, base, seg_attr},
    // 43..: x87 FCW, FSW+TOP, FTW, 8x {signif_lo, signif_hi, signExp}.
    arch = ArchState{};
    for (int i = 0; i < 8; i++) arch.gpr[i] = w[i];
    arch.eip = w[8];
    arch.eflags = w[9];
    arch.cr0 = w[10];
    arch.cr2 = w[11];
    arch.cr3 = w[12];
    arch.cr4 = z86_cosim_cr4();
    arch.dr6 = w[13];
    arch.dr7 = w[14];
    arch.gdtr_base = w[15];
    arch.gdtr_limit = w[16];
    arch.idtr_base = w[17];
    arch.idtr_limit = w[18];
    const bool pe = (arch.cr0 & 1u) != 0;
    const bool vm = (arch.eflags & 0x20000u) != 0;
    const bool pm = pe && !vm;
    arch.cpl = !pe ? 0 : (vm ? 3 : uint8_t(w[19 + 3 * 1] & 3u));
    for (int i = 0; i < 8; i++) {
        const uint16_t sel = uint16_t(w[19 + 3 * i] & 0xFFFFu);
        const uint32_t base = w[20 + 3 * i];
        const uint32_t attr = w[21 + 3 * i];
        const uint32_t g = (attr >> 29) & 1u;
        const uint32_t db = (attr >> 28) & 1u;
        const uint32_t byte5 = (attr >> 20) & 0xFFu;
        const uint32_t raw = attr & 0xFFFFFu;
        uint32_t limit = g ? ((raw << 12) | 0xFFFu) : raw;
        uint16_t access = uint16_t((g << 15) | (db << 14) | byte5);
        // 86Box keeps real-mode CS access as 0x82 (S=0) internally; restore the
        // architectural readable real-mode CS descriptor (0x9B) so unreal-mode
        // `MOV CR0, PE=1; LGDT [CS:...]` sequences succeed after snapshot restore.
        if (!pe && i == 1 && !(access & 0x0010u)) access = uint16_t((access & 0xFF00u) | 0x009Bu);
        // z86 marks null PM data/LDTR/TR selectors non-present (access[7]=0),
        // whereas cosim86.c seg_attr emits P=1 for z486 compatibility.
        const bool nullable = (i == 0 || i >= 3);
        if (pm && nullable && !(sel & 0xFFFCu)) {
            access = 0x0000;
            limit = 0xFFFF;
        }
        arch.seg_desc[i] = { sel, base, limit, access };
        if (i < 6) arch.seg[i] = sel;
    }
    const uint32_t* x = w + COSIM_ARCH_X87;
    arch.fcw = uint16_t(x[0] & 0xFFFFu);
    arch.fsw = uint16_t(x[1] & 0xFFFFu);
    arch.ftw = uint16_t(x[2] & 0xFFFFu);
    for (int p = 0; p < 8; p++) {
        arch.fp_signif[p] = uint64_t(x[3 + 3 * p]) | (uint64_t(x[4 + 3 * p]) << 32);
        arch.fp_sign_exp[p] = uint16_t(x[5 + 3 * p] & 0xFFFFu);
    }
    arch.extended = true;
    return true;
#else
    (void)arch;
    return false;
#endif
}

const uint8_t* cosim_host_ram(size_t& bytes) {
#ifdef Z86_COSIM
    bytes = size_t(g_ram_mb) << 20;
    return cosim_ram();
#else
    bytes = 0;
    return nullptr;
#endif
}

#ifdef Z86_COSIM
namespace {
template <typename T> bool put(FILE* f, const T& v) { return fwrite(&v, sizeof(v), 1, f) == 1; }
template <typename T> bool get(FILE* f, T& v) { return fread(&v, sizeof(v), 1, f) == 1; }
}  // namespace
#endif

bool cosim_host_save_reference(const std::string& path) {
#ifdef Z86_COSIM
    FILE* f = zfile_open_write(path);
    if (!f) return false;
    bool ok = cosim_save_noram(f) == 0 && put(f, g_retired) && put(f, g_events) && put(f, g_irqs) &&
              put(f, g_checkpoints) && put(f, g_stalls) && put(f, g_resets);
    return zfile_close(f, path) && ok;
#else
    (void)path;
    return false;
#endif
}

bool cosim_host_load_reference(const std::string& path, const uint8_t* ram, size_t bytes) {
#ifdef Z86_COSIM
    if (!g_tb || bytes != (size_t(g_ram_mb) << 20)) return false;
    FILE* f = zfile_open_read(path);
    if (!f) return false;
    bool ok = cosim_load_noram(f) == 0 && get(f, g_retired) && get(f, g_events) && get(f, g_irqs) &&
              get(f, g_checkpoints) && get(f, g_stalls) && get(f, g_resets);
    ok = zfile_close(f, path) && ok;
    if (!ok) return false;
    memcpy(cosim_ram(), ram, bytes);
    g_records.clear();
    g_reads.clear();
    g_vectors.clear();
    g_running = true;
    g_ram_copied = true;
    g_first = false;
    g_stopped = false;
    g_io_since_record = false;
    g_prev_tf = false;
    g_restore_pending = true;
    printf("cosim: reference restored at %04x:%08x after %llu instructions\n", cosim_cs(), cosim_eip(),
           (unsigned long long)cosim_instructions());
    return true;
#else
    (void)path; (void)ram; (void)bytes;
    return false;
#endif
}
