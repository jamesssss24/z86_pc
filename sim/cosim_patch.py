#!/usr/bin/env python3
"""Prepare 86Box co-simulation sources for z86's P6/IA-32 contract.

1. Patches cosim86.c to count wrong-path VGA reads (A0000-BFFFF) and invoke
   z86_cosim_on_init / z86_cosim_on_reset hooks in sim/cosim_glue.c.
2. When --cpu-dir and --gen-dir are given, emits P6-aligned header/source
   copies into the ignored build directory (conditional descriptor A-bit
   updates and 8-byte descriptor RMW, 32-bit PUSH Sreg word stores, IA-32
   LAR/LSL system-type & limit rules, CMOV read-before-select, CMPXCHG
   mismatch writeback, and P6 CR0/CR4/DR6/DR7/LMSW masks).
"""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]


def cmov_read_correction(source: str) -> str:
    """IA-32 CMOVcc: perform memory read/fault checks before conditional select."""
    start = source.index('#    define opCMOV(condition)')
    end = source.index('// clang-format off', start)
    original = source[start:end]
    assert original.count('if (cond_##condition)') == 4
    assert original.count('temp = geteaw();') == original.count('temp = geteal();') == 2
    blocks = []
    for size, address in (('w', 16), ('w', 32), ('l', 16), ('l', 32)):
        ctype = 'uint16_t' if size == 'w' else 'uint32_t'
        span = 1 if size == 'w' else 3
        blocks.append(f'''static int opCMOV##condition##_{size}_a{address}(uint32_t fetchdat)
{{
    fetch_ea_{address}(fetchdat);
    {ctype} temp;
    if (cpu_mod == 3) temp = cpu_state.regs[cpu_rm].{size};
    else {{
        SEG_CHECK_READ(cpu_state.ea_seg);
        CHECK_READ(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + {span});
        temp = getea{size}();
        if (cpu_state.abrt) return 1;
    }}
    if (cond_##condition) cpu_state.regs[cpu_reg].{size} = temp;
    CLOCK_CYCLES(1);
    return 0;
}}''')
    macro = '#    define opCMOV(condition) \\\n' + ' \\\n'.join('\n'.join(blocks).splitlines()) + '\n\n'
    return source[:start] + macro + source[end:]


def system_corrections(control: str, pmode: str) -> tuple[str, str]:
    """P6 reserved DR6/DR7 masks and low-4-bit LMSW update."""
    old = 'dr[6] = (dr[6] & 0xffff0ff0) | (cpu_state.regs[cpu_rm].l & 0x0000f00f);'
    assert control.count(old) == 2
    control = control.replace(old, 'dr[6] = 0xffff0ff0 | (cpu_state.regs[cpu_rm].l & 0x0000e00f);')
    old = 'dr[7] = cpu_state.regs[cpu_rm].l | (is586 ? 0x00000400 : 0);'
    assert control.count(old) == 2
    control = control.replace(old, 'dr[7] = (cpu_state.regs[cpu_rm].l & 0xffff2bff) | 0x400;')
    assert pmode.count('msw = tempw;') == 1
    pmode = pmode.replace('msw = tempw;', 'msw = (msw & 0xfff1) | (tempw & 0xf); /* P6 LMSW */')
    return control, pmode


def rmw_corrections(source: str) -> str:
    """IA-32 CMPXCHG/CMPXCHG8B: write old memory on mismatch and check 8-byte bounds."""
    for size, acc in (('b', 'AL'), ('w', 'AX'), ('l', 'EAX')):
        old = f'else\n        {acc} = temp;'
        assert source.count(old) == 2
        source = source.replace(old, f'else {{\n        setea{size}(temp);\n        {acc} = temp;\n    }}')
    old = '        EAX = temp;\n        EDX = temp_hi;'
    assert source.count(old) == 2
    source = source.replace(old, old + '\n        seteal(temp);\n        writememl(easeg, cpu_state.eaaddr + 4, temp_hi);')
    start = source.index('opCMPXCHG8B_a16')
    end = source.index('/* dest = eab', start)
    block = source[start:end]
    old = 'CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 3UL);'
    assert block.count(old) == 2
    source = source[:start] + block.replace(old, old.replace('3UL', '7UL')) + source[end:]
    return source


def query_corrections(source: str) -> str:
    """IA-32 Vol. 2 LAR/LSL valid system descriptor types and full-limit truncation."""
    for name, invalid in [('LAR', (0, 6, 7, 8, 10, 13, 14, 15)),
                          ('LSL', (0, 4, 5, 6, 7, 8, 10, 12, 13, 14, 15))]:
        start = source.index('#define op' + name + '(')
        end = source.index('\nop' + name + '(w_a16', start)
        macro = source[start:end]
        marker = '        if ((desc & 0x1c00)'
        at = macro.index(marker)
        cases = ' '.join(f'case 0x{kind << 8:03x}:' for kind in invalid)
        addition = ('        if (!(desc & 0x1000)) { \\\n'
                    f'            switch (desc & 0xf00) {{ {cases} valid = 0; break; default: break; }} \\\n'
                    '        } \\\n')
        macro = macro[:at] + addition + macro[at:]
        if name == 'LSL':
            first = macro.index('            if (is32) {')
            last = macro.index('            cpl_override = 0;', first)
            replacement = '''            uint32_t address = ((sel & 4) ? ldt.base : gdt.base) + (sel & ~7); \\
            uint32_t limit = readmemw(0, address); \\
            uint8_t attributes = readmemb(0, address + 6); \\
            limit |= (uint32_t)(attributes & 15) << 16; \\
            if (attributes & 0x80) limit = (limit << 12) | 0xfff; \\
            if (is32) cpu_state.regs[cpu_reg].l = limit; \\
            else cpu_state.regs[cpu_reg].w = (uint16_t)limit; \\
'''
            macro = macro[:first] + replacement + macro[last:]
        source = source[:start] + macro + source[end:]
    return source


def patch_cosim86(source: Path, target: Path) -> None:
    text = source.read_text()
    old = ('        while (i < dev_rd.tail && dev_rd.v[i].addr != phys && dev_rd.v[i].addr == dev_last) {\n'
           '            dev_cur++;\n')
    new = ('        while (i < dev_rd.tail && dev_rd.v[i].addr != phys) {\n'
           '            if (dev_rd.v[i].addr != dev_last) z86_cosim_device_read_skipped(dev_rd.v[i].addr, phys);\n'
           '            dev_cur++;\n')
    if text.count(old) != 1:
        sys.exit(f'{source}: the device-read loop was not found exactly once')
    declaration = 'static uint32_t dev_last = 0xFFFFFFFFu;\n'
    if text.count(declaration) != 1:
        sys.exit(f'{source}: dev_last was not found exactly once')
    decls = (declaration +
             'void z86_cosim_device_read_skipped(uint32_t skipped, uint32_t wanted);\n'
             'void z86_cosim_on_init(void);\n'
             'void z86_cosim_on_reset(void);\n')
    text = text.replace(declaration, decls).replace(old, new)
    fpu_decl = 'static int cur_fpu;\n'
    if text.count(fpu_decl) != 1:
        sys.exit(f'{source}: cur_fpu declaration not found')
    text = text.replace(fpu_decl, 'static int cur_fpu;\nstatic int cur_xload;\n')
    fpu_anchor = '    cur_fpu = 0;\n'
    if text.count(fpu_anchor) != 1:
        sys.exit(f'{source}: cur_fpu anchor not found in hist_add')
    text = text.replace(fpu_anchor, '    cur_fpu = 0;\n    cur_xload = 0;\n')
    pref_anchor = (
        '            b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3)\n'
        '            continue;\n'
        '        cur_fpu = (b & 0xF8) == 0xD8;\n'
    )
    if text.count(pref_anchor) != 1:
        sys.exit(f'{source}: prefix scan anchor not found in hist_add')
    text = text.replace(
        pref_anchor,
        '            b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3) {\n'
        '            if (b == 0xF0) cur_xload = 1;\n'
        '            continue;\n'
        '        }\n'
        '        cur_fpu = (b & 0xF8) == 0xD8;\n'
        '        /* P6 619 MSROM XLOAD / XLOAD.LOCK (E13/E14/E43/E50/E157/E241/E244) checks\n'
        '         * write permission (W=1 in #PF error code) on the initial RMW load. */\n'
        '        if (b == 0x86 || b == 0x87) {\n'
        '            cur_xload = 1;\n'
        '        } else if ((b == 0xC0 || b == 0xC1 || (b >= 0xD0 && b <= 0xD3)) && i + 1 < 8) {\n'
        '            uint8_t m = h->bytes[i + 1], reg = (m >> 3) & 7;\n'
        '            if ((m & 0xC0) != 0xC0 && (reg == 2 || reg == 3)) cur_xload = 1;\n'
        '        } else if (b == 0x0F && i + 2 < 8) {\n'
        '            uint8_t b2 = h->bytes[i + 1], m = h->bytes[i + 2];\n'
        '            if ((m & 0xC0) != 0xC0 &&\n'
        '                (b2 == 0xAB || b2 == 0xB3 || b2 == 0xBB ||\n'
        '                 b2 == 0xB0 || b2 == 0xB1 || b2 == 0xC0 || b2 == 0xC1 ||\n'
        '                 (b2 == 0xC7 && ((m >> 3) & 7) == 1)))\n'
        '                cur_xload = 1;\n'
        '        }\n',
    )
    # P6 XLOAD / XLOAD.LOCK translates RMW loads with write permission (W=1 in #PF error code).
    walk_anchor = '    int user = (CPL == 3) && !cpl_override;\n'
    if text.count(walk_anchor) != 1:
        sys.exit(f'{source}: walk user anchor not found')
    text = text.replace(
        walk_anchor,
        walk_anchor +
        '    if (!write && !probe_only && cur_xload && !cpl_override && (lin - (cs + cpu_state.oldpc)) >= 15u)\n'
        '        write = 1;\n',
    )
    init_anchor = '    is486 = 1;\n'
    if text.count(init_anchor) != 1:
        sys.exit(f'{source}: is486 = 1 anchor not found in cosim_init')
    text = text.replace(init_anchor, init_anchor + '    z86_cosim_on_init();\n')
    # P6 STA translates both pages of a page-crossing store before retirement, so a
    # second-page #PF never commits partial page-0 bytes (unlike z486's split_write_first).
    split_anchor = '    iss_split_write_first = 1;'
    if text.count(split_anchor) != 1:
        sys.exit(f'{source}: iss_split_write_first anchor not found in cosim_init')
    text = text.replace(split_anchor, '    iss_split_write_first = 0;')
    split_str_anchor = 'static void split_string_store(uint8_t op, int a32, int rep_string) {\n'
    if text.count(split_str_anchor) != 1:
        sys.exit(f'{source}: split_string_store anchor not found')
    text = text.replace(split_str_anchor, split_str_anchor + '    if (!iss_split_write_first) return;\n')
    # IA-32 / P6 puts the exact faulting linear address in CR2 on code-fetch #PF
    # (not z486's 16-byte-aligned lin & ~0xFu).
    cr2_anchor = '    cr2 = (iss_code_fetch || read_type == 1) ? (lin & ~0xFu) : lin;'
    if text.count(cr2_anchor) != 1:
        sys.exit(f'{source}: cr2 code-fetch anchor not found in walk')
    text = text.replace(cr2_anchor, '    cr2 = lin;')
    # z86 with PROTECT_UMA_ROM=1 discards writes to 0xC0000..0xFFFFF inside
    # store_queue before the external bus; do not expect a bus write in stage_w.
    uma_wr_anchor = (
        '    q_push_ev(&stage_w, (ev_t){ .addr = phys, .val = v, .silent = (uint8_t)silent, .fpu = (uint8_t)cur_fpu });\n'
        '    if (phys >= DEV_LO && phys < DEV_HI) return 1;          /* device */\n'
        '    if ((phys >> 18) == 3) return 1;                        /* write-protected C0000-FFFFF */\n'
    )
    uma_wr_new = (
        '    if ((phys >> 18) == 3) return 1;                        /* write-protected C0000-FFFFF */\n'
        '    q_push_ev(&stage_w, (ev_t){ .addr = phys, .val = v, .silent = (uint8_t)silent, .fpu = (uint8_t)cur_fpu });\n'
        '    if (phys >= DEV_LO && phys < DEV_HI) return 1;          /* device */\n'
    )
    if text.count(uma_wr_anchor) != 1:
        sys.exit(f'{source}: UMA wr_hook anchor not found')
    text = text.replace(uma_wr_anchor, uma_wr_new)
    reset_anchor = '    fpu_state.tag = 0xFFFF;\n'
    if text.count(reset_anchor) != 1:
        sys.exit(f'{source}: fpu_state.tag anchor not found in cosim_reset')
    text = text.replace(reset_anchor, reset_anchor + '    z86_cosim_on_reset();\n')
    step_anchor = '    oldcs = CS;\n    oldcpl = CPL;\n    cpu_state.oldpc = cpu_state.pc;\n'
    if text.count(step_anchor) != 1:
        sys.exit(f'{source}: oldpc step anchor not found in cosim_step')
    text = text.replace(
        step_anchor,
        step_anchor + '    cpu_state.temp_CS = CS;\n    cpu_state.temp_cs = cs;\n    cpu_state.temp_pc = cpu_state.pc;\n',
    )
    # In match_write(), only skip a completed-except-for-silent-writes oldest
    # instruction ahead of the ram[phys]==val no-op check when phys matches an
    # unmatched entry in a younger queued instruction. That prevents a younger
    # instruction's real write from being swallowed as ram[phys]==val while also
    # preventing a trailing silent byte from an earlier store (e.g. an 8-byte
    # TSS descriptor update) from prematurely retiring an older all-silent store
    # that has not drained from z86's store buffer yet.
    old_mw = (
        '        /* z486 rewrote a byte with its value: no effect. */\n'
        '        if (in_ram(phys) && ram[phys & rammask] == val)\n'
        '            return COSIM_OK;\n'
        '        /* The oldest instruction has only silent writes left, which z486\n'
        '         * did not do: it is complete. */\n'
        '        int only_silent = 1;\n'
        '        for (size_t i = exp_w.head; i < end; i++)\n'
        '            if (!exp_w.v[i].done && !exp_w.v[i].silent) only_silent = 0;\n'
        '        if (only_silent) {\n'
        '            for (size_t i = exp_w.head; i < end; i++) exp_w.v[i].done = 1;\n'
        '            continue;\n'
        '        }\n'
    )
    new_mw = (
        '        /* The oldest instruction has only silent writes left, which z486\n'
        '         * did not do: it is complete. */\n'
        '        int only_silent = 1;\n'
        '        for (size_t i = exp_w.head; i < end; i++)\n'
        '            if (!exp_w.v[i].done && !exp_w.v[i].silent) only_silent = 0;\n'
        '        if (only_silent) {\n'
        '            int in_younger = 0;\n'
        '            for (size_t i = end; i < exp_w.tail; i++) {\n'
        '                if (!exp_w.v[i].done && exp_w.v[i].addr == phys) { in_younger = 1; break; }\n'
        '            }\n'
        '            if (in_younger) {\n'
        '                for (size_t i = exp_w.head; i < end; i++) exp_w.v[i].done = 1;\n'
        '                continue;\n'
        '            }\n'
        '        }\n'
        '        /* z486 rewrote a byte with its value: no effect. */\n'
        '        if (in_ram(phys) && ram[phys & rammask] == val)\n'
        '            return COSIM_OK;\n'
        '        if (only_silent) {\n'
        '            for (size_t i = exp_w.head; i < end; i++) exp_w.v[i].done = 1;\n'
        '            continue;\n'
        '        }\n'
    )
    if text.count(old_mw) != 1:
        sys.exit(f'{source}: match_write silent-write block not found')
    text = text.replace(old_mw, new_mw)
    text += '''
void z86_cosim_on_init_segs(void) {
    init_seg(&ldt, 0, 0, 0xffff, 0x82, 0);
    init_seg(&tr, 0, 0, 0xffff, 0x8b, 0);
    init_seg(&cpu_state.seg_cs, 0xF000, 0xFFFF0000u, 0xFFFF, 0x9b, 0);
}

int z86_cosim_code32(void) { return use32 != 0; }

int z86_cosim_last_was_fnstsw_ax(void) {
    if (ninsn == 0) return 0;
    const uint8_t *b = hist[(ninsn - 1) % HIST].bytes;
    return (b[0] == 0xdf && b[1] == 0xe0) || (b[0] == 0x9b && b[1] == 0xdf && b[2] == 0xe0);
}

int z86_cosim_last_was_rdtsc(void) {
    if (ninsn == 0) return 0;
    const uint8_t *b = hist[(ninsn - 1) % HIST].bytes;
    return b[0] == 0x0f && b[1] == 0x31;
}

void pc_reference_push_segment(uint16_t selector) {
    uint32_t offset = stack32 ? (ESP - 4) : ((SP - 4) & 0xffffu);
    writememw(ss, offset, selector);
    if (!cpu_state.abrt) {
        if (stack32) ESP -= 4;
        else SP -= 4;
    }
}

void pc_reference_accessed(uint32_t address, const uint16_t *d) {
    writememl(0, address, (uint32_t)d[0] | ((uint32_t)d[1] << 16));
    writememl(0, address + 4, (uint32_t)(d[2] | 0x0100u) | ((uint32_t)d[3] << 16));
}

void pc_reference_busy(uint32_t address) {
    uint32_t lo = readmeml(0, address);
    uint32_t hi = readmeml(0, address + 4);
    if (!cpu_state.abrt) {
        writememl(0, address, lo);
        writememl(0, address + 4, hi | 0x0200u);
    }
}

int __wrap_is_lock_legal(uint32_t f) {
    (void)f;
    insn_t d;
    decode_with(peek_lin, cs + cpu_state.pc - 1, use32 != 0, &d);
    if (!d.has_modrm || d.mod == 3) return 0;
    if (d.op == 0x0f)
        return d.op2 == 0xab || d.op2 == 0xb0 || d.op2 == 0xb1 ||
               d.op2 == 0xb3 || d.op2 == 0xbb || d.op2 == 0xc0 || d.op2 == 0xc1 ||
               (d.op2 == 0xba && d.reg >= 5) || (d.op2 == 0xc7 && d.reg == 1);
    if (d.op < 0x40) return (d.op & 7) < 2 && ((d.op >> 3) & 7) != 7;
    if (d.op == 0x80 || d.op == 0x81 || d.op == 0x83) return d.reg != 7;
    if (d.op == 0x86 || d.op == 0x87) return 1;
    if (d.op == 0xf6 || d.op == 0xf7) return d.reg == 2 || d.reg == 3;
    if (d.op == 0xfe || d.op == 0xff) return d.reg <= 1;
    return 0;
}
'''
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text)


def generate_p6_cpu_sources(cpu_dir: Path, gen_dir: Path) -> None:
    gen_dir.mkdir(parents=True, exist_ok=True)

    table = (cpu_dir / '386_ops.h').read_text()
    for name in ('mov', 'atomic'):
        inc = f'#include "x86_ops_{name}.h"'
        assert table.count(inc) == 1
        table = table.replace(inc, '#undef OPS_286_386\n' + inc + '\n#define OPS_286_386')
    # Expose P6 WRMSR (0F 30), RDTSC (0F 31), RDMSR (0F 32), and CMPXCHG8B (0F C7 /1) in ops_2386_486_0f.
    msr_anchor = 'const OpFn OP_TABLE(486_0f)[1024] = {'
    assert table.count(msr_anchor) == 1
    idx486 = table.index(msr_anchor)
    end486 = table.index('\n};', idx486)
    blk486 = table[idx486:end486]
    old_row30 = '/*30*/  ILLEGAL,        ILLEGAL,        ILLEGAL,'
    new_row30 = '/*30*/  opWRMSR,        opRDTSC,        opRDMSR,'
    assert blk486.count(old_row30) == 4
    blk486 = blk486.replace(old_row30, new_row30)
    for addr_sz in ('a16', 'a32'):
        for op_sz in ('w', 'l'):
            old_c0 = (f'/*c0*/  opXADD_b_{addr_sz},   opXADD_{op_sz}_{addr_sz},   '
                      f'ILLEGAL,        ILLEGAL,        ILLEGAL,        ILLEGAL,        ILLEGAL,        ILLEGAL,        opBSWAP_EAX,')
            new_c0 = (f'/*c0*/  opXADD_b_{addr_sz},   opXADD_{op_sz}_{addr_sz},   '
                      f'ILLEGAL,        ILLEGAL,        ILLEGAL,        ILLEGAL,        ILLEGAL,        opCMPXCHG8B_{addr_sz},opBSWAP_EAX,')
            assert blk486.count(old_c0) == 1, f'0F C7 anchor ({addr_sz}/{op_sz}) not found in 486_0f'
            blk486 = blk486.replace(old_c0, new_c0)
    table = (table[:idx486] +
             '#include "x86_ops_msr.h"\n' +
             blk486 +
             table[end486:])
    (gen_dir / '386_ops.h').write_text(table)

    stack = (cpu_dir / 'x86_ops_stack.h').read_text()
    assert stack.count('PUSH_L(seg);') == 1
    stack = ('void pc_reference_push_segment(uint16_t);\n' +
             stack.replace('PUSH_L(seg);', 'pc_reference_push_segment(seg);'))
    (gen_dir / 'x86_ops_stack.h').write_text(stack)

    (gen_dir / 'x86_ops_mov.h').write_text(
        cmov_read_correction((cpu_dir / 'x86_ops_mov.h').read_text()))

    control, pmode = system_corrections(
        (cpu_dir / 'x86_ops_mov_ctrl_2386.h').read_text(),
        (cpu_dir / 'x86_ops_pmode.h').read_text(),
    )
    # P6 CR0 write mask (0xE005003F | 0x10, no delayed PG readback inversion) and CR4 reserved-bit #GP(0).
    control = control.replace('if (cpu_flush_pending)\n                cpu_state.regs[cpu_rm].l ^= 0x80000000;',
                              '/* P6: immediate CR0.PG readback */')
    assert control.count('cr0 = cpu_state.regs[cpu_rm].l;') == 2
    control = control.replace('cr0 = cpu_state.regs[cpu_rm].l;',
                              'cr0 = (cpu_state.regs[cpu_rm].l & 0xe005003fu) | 0x10u;')
    old_cr4 = 'cr4 = cpu_state.regs[cpu_rm].l & cpu_CR4_mask;'
    assert control.count(old_cr4) == 2
    control = control.replace(
        old_cr4,
        'if (cpu_state.regs[cpu_rm].l & ~cpu_CR4_mask) { x86gpf(NULL, 0); return 1; }\n                ' + old_cr4,
    )
    (gen_dir / 'x86_ops_mov_ctrl_2386.h').write_text(control)

    pmode = query_corrections(pmode)
    assert pmode.count('writememb(0, addr + 5, access);') == 1
    pmode = ('void pc_reference_busy(uint32_t);\n' +
             pmode.replace('writememb(0, addr + 5, access);', 'pc_reference_busy(addr);'))
    # P6 SMSW r32 stores all 32 bits of CR0 (IA-32 Vol. 2 SMSW); 86Box uses 16-bit seteaw(cr0).
    old_smsw = 'if (is386 && is32 && (cpu_mod == 3)) {\n                if (is486 || isibm486)\n                    seteaw(cr0);'
    assert pmode.count(old_smsw) == 1
    pmode = pmode.replace(
        old_smsw,
        'if (is386 && is32 && (cpu_mod == 3)) {\n                if (is486 || isibm486)\n                    seteal(cr0);',
    )
    # P6 SLDT r32 and STR r32 zero-extend the 16-bit selector into the 32-bit register
    # (IA-32 Vol. 2 SLDT/STR: upper 16 bits cleared on Pentium Pro+, undefined on 386/486).
    for seg_expr in ('ldt.seg', 'tr.seg'):
        old_store = f'            seteaw({seg_expr});'
        assert pmode.count(old_store) == 1, f'seteaw({seg_expr}) anchor not found in x86_ops_pmode.h'
        pmode = pmode.replace(
            old_store,
            f'            if ((cpu_state.op32 & 0x100) && (cpu_mod == 3)) seteal((uint32_t){seg_expr}); else seteaw({seg_expr});',
        )
    (gen_dir / 'x86_ops_pmode.h').write_text(pmode)

    atomic = rmw_corrections((cpu_dir / 'x86_ops_atomic.h').read_text())
    # 86Box opCMPXCHG_* / opXADD_* call SEG_CHECK_WRITE/CHECK_WRITE even for cpu_mod==3
    # (register operands), causing spurious #GP(0) from stale eaaddr. Guard with cpu_mod != 3.
    atomic, n_cmpx = re.subn(
        r'    SEG_CHECK_WRITE\(cpu_state\.ea_seg\);\n    (CHECK_WRITE\([^\n]+\);)',
        r'    if (cpu_mod != 3) { SEG_CHECK_WRITE(cpu_state.ea_seg); \1 }',
        atomic,
    )
    assert n_cmpx == 8, f'expected 8 CMPXCHG CHECK_WRITE sites, got {n_cmpx}'
    atomic, n_xadd = re.subn(
        r'    SEG_CHECK_WRITE\(cpu_state\.ea_seg\);\n    src ',
        r'    if (cpu_mod != 3) { SEG_CHECK_WRITE(cpu_state.ea_seg); }\n    src ',
        atomic,
    )
    assert n_xadd == 6, f'expected 6 XADD SEG_CHECK_WRITE sites, got {n_xadd}'
    # IA-32 SDM CMPXCHG8B (0F C7 /1): non-/1 encodings raise #UD (rmw_corrections
    # already fixes the 8-byte write check and mismatch writeback).
    old_cx8_mod = '    if (cpu_mod == 3) {'
    assert atomic.count(old_cx8_mod) == 2, 'CMPXCHG8B cpu_mod check not found in x86_ops_atomic.h'
    atomic = atomic.replace(old_cx8_mod, '    if (cpu_mod == 3 || cpu_reg != 1) {')
    (gen_dir / 'x86_ops_atomic.h').write_text(atomic)

    # P6 16-bit SHLD/SHRD with count 17..31 (architecturally undefined): P6's E99
    # word shifter repeats dest:src:dest every 32 bits, whereas 86Box's 386/486
    # formula uses dest:src:src (SHLD) / src:src:dest (SHRD). Align the reference
    # to P6 silicon so hwstress and other 16-bit double-shift tests stay in lockstep.
    shift = (cpu_dir / 'x86_ops_shift.h').read_text()
    old_shld_w = (
        '        templ = ((uint64_t) tempw << 32) |                    \\\n'
        '                ((uint64_t) cpu_state.regs[cpu_reg].w << 16) |\\\n'
        '                cpu_state.regs[cpu_reg].w;                    \\'
    )
    new_shld_w = (
        '        templ = ((uint64_t) tempw << 32) |                    \\\n'
        '                ((uint64_t) cpu_state.regs[cpu_reg].w << 16) |\\\n'
        '                tempw;                                        \\'
    )
    old_shrd_w = (
        '        templ = tempw |                                    \\\n'
        '                ((uint64_t) cpu_state.regs[cpu_reg].w << 16) |\\\n'
        '                ((uint64_t) cpu_state.regs[cpu_reg].w << 32);\\'
    )
    new_shrd_w = (
        '        templ = tempw |                                    \\\n'
        '                ((uint64_t) cpu_state.regs[cpu_reg].w << 16) |\\\n'
        '                ((uint64_t) tempw << 32);                  \\'
    )
    assert shift.count(old_shld_w) == 1, 'SHLD_w anchor not found in x86_ops_shift.h'
    assert shift.count(old_shrd_w) == 1, 'SHRD_w anchor not found in x86_ops_shift.h'
    (gen_dir / 'x86_ops_shift.h').write_text(
        shift.replace(old_shld_w, new_shld_w).replace(old_shrd_w, new_shrd_w)
    )

    # Intel SDM BT/BTS/BTR/BTC r/m16, imm8 masks the bit offset modulo 16 (and
    # r/m32 modulo 32). 86Box's opBA_w_* shifts by unmasked `count` (C UB / mod 32).
    bit_ops = (cpu_dir / 'x86_ops_bit.h').read_text()
    old_ba_w = '    temp  = geteaw();\n    count = getbyte();\n'
    new_ba_w = '    temp  = geteaw();\n    count = getbyte() & 15;\n'
    old_ba_l = '    temp  = geteal();\n    count = getbyte();\n'
    new_ba_l = '    temp  = geteal();\n    count = getbyte() & 31;\n'
    assert bit_ops.count(old_ba_w) == 2, 'opBA_w anchor not found in x86_ops_bit.h'
    assert bit_ops.count(old_ba_l) == 2, 'opBA_l anchor not found in x86_ops_bit.h'
    (gen_dir / 'x86_ops_bit.h').write_text(
        bit_ops.replace(old_ba_w, new_ba_w).replace(old_ba_l, new_ba_l)
    )

    # Intel SDM Vol. 3A §6.15: segment limit violations on SS raise #SS(0) (vector 12),
    # not #GP(0) (vector 13). 86Box's CHECK_READ / CHECK_WRITE macros unconditionally call x86gpf.
    common_h = (cpu_dir / '386_common.h').read_text()
    for msg in ('Limit check (READ)', 'Limit check (WRITE)', 'Limit check (WRITE REP)'):
        old_lim = f'        x86gpf("{msg}", 0);'
        new_lim = f'        if ((chseg) == &cpu_state.seg_ss) x86ss(NULL, 0); else x86gpf("{msg}", 0);'
        assert common_h.count(old_lim) >= 1, f'{msg} anchor not found in 386_common.h'
        common_h = common_h.replace(old_lim, new_lim)
    (gen_dir / '386_common.h').write_text(common_h)

    segments = (cpu_dir / 'x86seg.c').read_text()
    pattern = r'writememw\(0, (addr|oaddr) \+ 4, (segdat[23]?)\[2\] \| 0x0?100\); /\* Set accessed bit[^\n]*'
    segments, count = re.subn(
        pattern,
        lambda m: f'if (!({m[2]}[2] & 0x100)) pc_reference_accessed({m[1]}, {m[2]}); /* PPro descriptor A-bit helper. */',
        segments,
    )
    assert count == 18
    # P6 msrom619 saves TSS.ES/CS/SS/DS as 16-bit word stores (leaving the
    # reserved upper 16 bits of each 32-bit TSS selector slot unmodified).
    for off, reg in (('0x48', 'ES'), ('0x4C', 'CS'), ('0x50', 'SS'), ('0x54', 'DS')):
        old_tss = f'        writememl(tr.base, {off}, {reg});\n'
        assert segments.count(old_tss) == 1
        segments = segments.replace(old_tss, f'        writememw(tr.base, {off}, {reg});\n')
    segments = '#include <stdint.h>\nvoid pc_reference_accessed(uint32_t,const uint16_t *);\n' + segments
    (gen_dir / 'x86seg.c').write_text(segments)

    # Intel SDM Vol. 1 §8.1.8: x87 control instructions (FLDENV/FLDCW/FNSTENV/FNSTCW,
    # FNCLEX/FNINIT, FRSTOR/FNSAVE/FNSTSW) do not update FIP/FCS/FOP/FDP/FDS.
    fpu_esc = (cpu_dir / 'x86_ops_fpu_2386.h').read_text()
    old_fpu_upd = (
        '    cpu_state.fpu_op = x87_op;\n'
        '    cpu_state.fpu_CS = cpu_state.temp_CS;\n'
        '    cpu_state.fpu_cs = cpu_state.temp_cs;\n'
        '    cpu_state.fpu_pc = cpu_state.temp_pc;\n'
        '    if ((x87_op & 0xff) < 0xc0)\n'
        '        fpu_postamble();\n'
    )
    assert fpu_esc.count(old_fpu_upd) == 16
    new_fpu_upd = (
        '    if (!ret && !z86_x87_is_control_op(x87_op)) {\n'
        '        cpu_state.fpu_op = x87_op;\n'
        '        cpu_state.fpu_CS = cpu_state.temp_CS;\n'
        '        cpu_state.fpu_cs = cpu_state.temp_cs;\n'
        '        cpu_state.fpu_pc = cpu_state.temp_pc;\n'
        '        if ((x87_op & 0xff) < 0xc0)\n'
        '            fpu_postamble();\n'
        '    } else if (!ret && x87_op == 0x3e3) {\n'
        '        cpu_state.fpu_op = 0; cpu_state.fpu_CS = 0; cpu_state.fpu_cs = 0;\n'
        '        cpu_state.fpu_pc = 0; cpu_state.fpu_DS = 0; cpu_state.fpu_ds = 0; cpu_state.fpu_ea = 0;\n'
        '    }\n'
    )
    helper = (
        'static inline int z86_x87_is_control_op(uint16_t op) {\n'
        '    const uint16_t esc = (op >> 8) & 7;\n'
        '    const uint8_t  rm  = op & 0xff;\n'
        '    const uint8_t  reg = (rm >> 3) & 7;\n'
        '    if (esc == 1 && rm < 0xc0 && reg >= 4) return 1;            /* D9 /4..7 FLDENV/FLDCW/FNSTENV/FNSTCW */\n'
        '    if (esc == 3 && (rm == 0xe2 || rm == 0xe3)) return 1;       /* DB E2/E3 FNCLEX/FNINIT */\n'
        '    if (esc == 5 && rm < 0xc0 && (reg == 4 || reg >= 6)) return 1; /* DD /4,/6,/7 FRSTOR/FNSAVE/FNSTSW */\n'
        '    if (esc == 7 && rm == 0xe0) return 1;                       /* DF E0 FNSTSW AX */\n'
        '    return 0;\n'
        '}\n\n'
    )
    (gen_dir / 'x86_ops_fpu_2386.h').write_text(helper + fpu_esc.replace(old_fpu_upd, new_fpu_upd))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('target', type=Path)
    parser.add_argument('--cpu-dir', type=Path, default=None)
    parser.add_argument('--gen-dir', type=Path, default=None)
    args = parser.parse_args()
    patch_cosim86(args.source, args.target)
    if args.cpu_dir is not None and args.gen_dir is not None:
        generate_p6_cpu_sources(args.cpu_dir, args.gen_dir)


if __name__ == '__main__':
    main()
