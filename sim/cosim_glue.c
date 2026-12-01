/* z86 Pentium Pro (0619h) reference glue for 86Box co-simulation. */
#include <stdint.h>
#include <stdio.h>
#include <86box/86box.h>
#include "cpu.h"

extern void z86_cosim_on_init_segs(void);
int is_vpc = 0;

/* P6 family/model/stepping 0619h, writable EFLAGS.ID, and 9-bit CR4 [8:0]. */
void z86_cosim_on_init(void) {
    is486 = 1;
    is586 = 1;
    CPUID = 0x0619;
    cpu_CR4_mask = 0x000001ffu;
}

void z86_cosim_on_reset(void) {
    cr0 = 0x60000010u;
    dr[6] = 0xffff0ff0u;
    dr[7] = 0x00000400u;
    gdt.limit = 0xffff;
    idt.limit = 0xffff;
    z86_cosim_on_init_segs();
    EDX = 0x0619;
}

/* z86's reset leaves EDX at its own value; cosim_reset sets 0619h. */
void z86_cosim_set_reg(int r, uint32_t value) { cpu_state.regs[r & 7].l = value; }

uint32_t z86_cosim_cs_base(void) { return cpu_state.seg_cs.base; }
uint32_t z86_cosim_cr4(void) { return cr4; }

extern void x86gpf(char *s, uint16_t error);

static uint64_t msr_bios_sign;
static uint64_t msr_apic_base = 0x00000000fee00900ull;
static uint64_t msr_pmc[2];
static uint32_t msr_perfevtsel[2];
static uint32_t msr_mcg_status;
static uint32_t msr_debugctl;
static uint64_t msr_mtrr_def;
static uint64_t msr_mtrr_phys[16];
static uint64_t msr_mtrr_fix64k;
static uint64_t msr_mtrr_fix16k[2];
static uint64_t msr_mtrr_fix4k[8];

int __wrap_cpu_has_feature(int feature) {
    return feature == CPU_FEATURE_CR4 || feature == CPU_FEATURE_VME ||
           feature == CPU_FEATURE_RDTSC || feature == CPU_FEATURE_MSR ||
           feature == CPU_FEATURE_CX8;
}

void __wrap_cpu_RDMSR(void) {
    if ((cr0 & 1) && CPL) { x86gpf(NULL, 0); return; }
    uint64_t v = 0;
    switch (ECX) {
        case 0x10:  v = tsc; break;
        case 0x1B:  v = msr_apic_base; break;
        case 0x2A:  v = 0x00000000ull; break;
        case 0x8B:  v = msr_bios_sign; break;
        case 0xC1:  v = msr_pmc[0]; break;
        case 0xC2:  v = msr_pmc[1]; break;
        case 0xFE:  v = 0x00000508ull; break;
        case 0x179: v = 0x00000105ull; break;
        case 0x17A: v = msr_mcg_status; break;
        case 0x186: v = msr_perfevtsel[0]; break;
        case 0x187: v = msr_perfevtsel[1]; break;
        case 0x1D9: v = msr_debugctl; break;
        case 0x250: v = msr_mtrr_fix64k; break;
        case 0x2FF: v = msr_mtrr_def; break;
        default:
            if (ECX >= 0x200 && ECX < 0x210)      v = msr_mtrr_phys[ECX - 0x200];
            else if (ECX >= 0x258 && ECX < 0x25A) v = msr_mtrr_fix16k[ECX - 0x258];
            else if (ECX >= 0x268 && ECX < 0x270) v = msr_mtrr_fix4k[ECX - 0x268];
            else { x86gpf(NULL, 0); return; }
    }
    EAX = (uint32_t)v;
    EDX = (uint32_t)(v >> 32);
}

void __wrap_cpu_WRMSR(void) {
    if ((cr0 & 1) && CPL) { x86gpf(NULL, 0); return; }
    uint64_t v = ((uint64_t)EDX << 32) | EAX;
    switch (ECX) {
        case 0x10:  tsc = v; break;
        case 0x1B:  if ((EAX & 0x000006FFu) || (EDX & 0xFFFFFFF0u)) { x86gpf(NULL, 0); return; } msr_apic_base = v; break;
        case 0x79:  break;
        case 0x8B:  msr_bios_sign = v; break;
        case 0xC1:  msr_pmc[0] = v; break;
        case 0xC2:  msr_pmc[1] = v; break;
        case 0x17A: msr_mcg_status = EAX & 0x7u; break;
        case 0x186: msr_perfevtsel[0] = EAX & 0xffdfffffu; break;
        case 0x187: msr_perfevtsel[1] = EAX & 0xff9fffffu; break;
        case 0x1D9: msr_debugctl = EAX; break;
        case 0x250: msr_mtrr_fix64k = v; break;
        case 0x2FF: msr_mtrr_def = v; break;
        default:
            if (ECX >= 0x200 && ECX < 0x210)      msr_mtrr_phys[ECX - 0x200] = v;
            else if (ECX >= 0x258 && ECX < 0x25A) msr_mtrr_fix16k[ECX - 0x258] = v;
            else if (ECX >= 0x268 && ECX < 0x270) msr_mtrr_fix4k[ECX - 0x268] = v;
            else { x86gpf(NULL, 0); return; }
    }
}

void __wrap_cpu_CPUID(void) {
    uint32_t leaf = EAX;
    EBX = ECX = 0;
    if (leaf == 0) {
        EAX = 2;
        EBX = 0x756e6547u;
        EDX = 0x49656e69u;
        ECX = 0x6c65746eu;
    } else if (leaf == 1) {
        EAX = 0x00000619u;
        EDX = 0x0000fbffu;
    } else {
        EAX = 0x03020101u;
#ifdef Z86_PROFILE_LITE
        EDX = 0x06040a42u; /* 8K I$ / 8K D$ / 256K L2 */
#else
        EDX = 0x08040c43u; /* 16K I$ / 16K D$ / 512K L2 */
#endif
    }
}

/* sim/cosim_patch.py: a device read the reference did not want (a wrong-path
 * z86 load reaching the bus). A stalled step is retried and may skip the same
 * read again; consecutive repeats are not counted twice. */
static uint64_t skipped_count;
static uint32_t last_skipped = 0xFFFFFFFFu, last_wanted = 0xFFFFFFFFu;

void z86_cosim_device_read_skipped(uint32_t skipped, uint32_t wanted) {
    if (skipped == last_skipped && wanted == last_wanted) return;
    last_skipped = skipped;
    last_wanted = wanted;
    if (++skipped_count <= 32)
        printf("cosim: skipped z86 device read %08x (the reference reads %08x)%s\n", skipped, wanted,
               skipped_count == 32 ? "; further skips are only counted" : "");
}

uint64_t z86_cosim_device_reads_skipped(void) { return skipped_count; }
