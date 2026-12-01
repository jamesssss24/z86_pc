// SPDX-License-Identifier: MIT
/* Non-intrusive hardware debugger CLI for z86_pc (ZCU104 / KV260).
 * Connects to z86_control via /dev/uioX (with /dev/mem fallback) without
 * acquiring z86-run's lock or disrupting a running z86-run instance.
 */
#define _GNU_SOURCE
#include "z86-platform.h"
#include "z86_memory_map.h"
#include "z86_regs.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>

#define DEFAULT_REGS_PHYS     UINT64_C(0xA0040000)
#define REGS_WINDOW_SIZE      0x10000U

/* REG_DBG_CTRL bits */
#define DBG_CMD_HALT          (1U << 0)
#define DBG_CMD_RESUME        (1U << 1)
#define DBG_CMD_STEP_CYCLES   (1U << 2)
#define DBG_CMD_STEP_INST     (1U << 3)
#define DBG_CMD_TRACE_CLEAR   (1U << 4)
#define DBG_CMD_CLR_REASON    (1U << 5)
#define DBG_CFG_TRACE_EN      (1U << 8)
#define DBG_CFG_TRACE_CYCLE   (1U << 9)
#define DBG_CFG_HALT_TRIPLE   (1U << 10)
#define DBG_CFG_HALT_FAULT    (1U << 11)
#define DBG_CFG_WD_IGN_HLT    (1U << 12)
#define DBG_CFG_WRITE         (1U << 31)

/* REG_DBG_STATUS bits */
#define DBG_ST_HALTED         (1U << 0)
#define DBG_ST_DRAINING       (1U << 1)
#define DBG_ST_STEPPING       (1U << 2)
#define DBG_ST_AXI_IDLE       (1U << 3)
#define DBG_ST_PRESENT        (1U << 24)

/* Indirect DBG_SEL indices (0x00..0x1f) */
enum dbg_sel_id {
	SEL_EAX        = 0x00,
	SEL_ECX        = 0x01,
	SEL_EDX        = 0x02,
	SEL_EBX        = 0x03,
	SEL_ESP        = 0x04,
	SEL_EBP        = 0x05,
	SEL_ESI        = 0x06,
	SEL_EDI        = 0x07,
	SEL_EIP        = 0x08,
	SEL_EFLAGS     = 0x09,
	SEL_CS_ES      = 0x0a,
	SEL_DS_SS      = 0x0b,
	SEL_GS_FS      = 0x0c,
	SEL_CS_BASE    = 0x0d,
	SEL_CR0        = 0x0e,
	SEL_CR2        = 0x0f,
	SEL_CR3        = 0x10,
	SEL_CR4        = 0x11,
	SEL_MODE_EVENT = 0x12,
	SEL_ROB_STATE  = 0x13,
	SEL_ROB_TAGS   = 0x14,
	SEL_ROB_FAULT  = 0x15,
	SEL_RS_ISSUE   = 0x16,
	SEL_FE_EXEC    = 0x17,
	SEL_MOB_STATE  = 0x18,
	SEL_D_ADDR     = 0x19,
	SEL_MEM_CTRL   = 0x1a,
	SEL_FE_PC      = 0x1b,
	SEL_CYCLES     = 0x1c,
	SEL_RETIRED    = 0x1d,
	SEL_UOPS_RET   = 0x1e,
	SEL_RECOVERIES = 0x1f,
};

struct z86_ptw_result {
	bool     present;
	bool     large_4m;
	uint32_t pde_phys;
	uint32_t pde;
	uint32_t pte_phys;
	uint32_t pte;
	uint32_t paddr;
	uint32_t page_rem;
};

struct z86_bp_spec {
	bool     enable;
	bool     cs_wild;
	bool     on_fetch;
	uint16_t cs;
	uint32_t eip;
};

/* Pure parser helpers (unit-tested in test_z86_dbg.c) */

int z86_dbg_parse_u32(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long long v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtoull(s, &end, 0);
	if (errno || end == s || *end != '\0' || v > UINT32_MAX)
		return -1;
	*out = (uint32_t)v;
	return 0;
}

int z86_dbg_parse_count(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long long v;
	unsigned long long mult = 1ULL;

	if (!s || !*s)
		return -1;
	if (!strcasecmp(s, "off") || !strcasecmp(s, "none")) {
		*out = 0;
		return 0;
	}
	errno = 0;
	v = strtoull(s, &end, 0);
	if (errno || end == s)
		return -1;
	if (*end != '\0') {
		if (!strcasecmp(end, "k"))
			mult = 1000ULL;
		else if (!strcasecmp(end, "m"))
			mult = 1000000ULL;
		else if (!strcasecmp(end, "ki"))
			mult = 1024ULL;
		else if (!strcasecmp(end, "mi"))
			mult = 1048576ULL;
		else
			return -1;
	}
	if (v > UINT32_MAX / mult)
		return -1;
	*out = (uint32_t)(v * mult);
	return 0;
}

int z86_dbg_parse_bp(const char *spec, bool on_fetch, struct z86_bp_spec *out)
{
	const char *colon;
	char *end = NULL;
	unsigned long long cs_val = 0, eip_val = 0;

	if (!spec || !*spec || !out)
		return -1;
	memset(out, 0, sizeof(*out));
	if (!strcasecmp(spec, "off") || !strcasecmp(spec, "none") ||
	    !strcasecmp(spec, "clear")) {
		out->enable = false;
		return 0;
	}
	out->enable = true;
	out->on_fetch = on_fetch;
	colon = strchr(spec, ':');
	if (!colon) {
		out->cs_wild = true;
		errno = 0;
		eip_val = strtoull(spec, &end, 16);
		if (errno || end == spec || *end != '\0' || eip_val > UINT32_MAX)
			return -1;
		out->eip = (uint32_t)eip_val;
		return 0;
	}
	if (colon == spec)
		return -1;
	if (colon - spec == 1 && spec[0] == '*') {
		out->cs_wild = true;
	} else {
		char cs_buf[32];
		size_t n = (size_t)(colon - spec);
		if (n >= sizeof(cs_buf))
			return -1;
		memcpy(cs_buf, spec, n);
		cs_buf[n] = '\0';
		errno = 0;
		cs_val = strtoull(cs_buf, &end, 16);
		if (errno || end == cs_buf || *end != '\0' || cs_val > 0xffffULL)
			return -1;
		out->cs = (uint16_t)cs_val;
		out->cs_wild = false;
	}
	errno = 0;
	eip_val = strtoull(colon + 1, &end, 16);
	if (errno || end == colon + 1 || *end != '\0' || eip_val > UINT32_MAX)
		return -1;
	out->eip = (uint32_t)eip_val;
	return 0;
}

int z86_dbg_parse_exc_spec(const char *spec, uint32_t *mask_out,
			   bool *triple_out)
{
	char buf[256];
	char *tok, *save = NULL;
	uint32_t mask = 0;
	bool triple = false;

	if (!spec || !*spec || !mask_out || !triple_out)
		return -1;
	if (!strcasecmp(spec, "off") || !strcasecmp(spec, "none")) {
		*mask_out = 0;
		*triple_out = false;
		return 0;
	}
	/* Allow raw numeric hex/dec bitmask directly. */
	if (isdigit((unsigned char)spec[0]) && !strchr(spec, ',')) {
		uint32_t v = 0;
		if (z86_dbg_parse_u32(spec, &v) != 0)
			return -1;
		*mask_out = v;
		*triple_out = false;
		return 0;
	}
	if (strlen(spec) >= sizeof(buf))
		return -1;
	strcpy(buf, spec);
	for (tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		if (tok[0] == '#')
			tok++;
		if (!strcasecmp(tok, "de")) mask |= (1U << 0);
		else if (!strcasecmp(tok, "db")) mask |= (1U << 1);
		else if (!strcasecmp(tok, "bp")) mask |= (1U << 3);
		else if (!strcasecmp(tok, "of")) mask |= (1U << 4);
		else if (!strcasecmp(tok, "br")) mask |= (1U << 5);
		else if (!strcasecmp(tok, "ud")) mask |= (1U << 6);
		else if (!strcasecmp(tok, "nm")) mask |= (1U << 7);
		else if (!strcasecmp(tok, "df")) mask |= (1U << 8);
		else if (!strcasecmp(tok, "ts")) mask |= (1U << 10);
		else if (!strcasecmp(tok, "np")) mask |= (1U << 11);
		else if (!strcasecmp(tok, "ss")) mask |= (1U << 12);
		else if (!strcasecmp(tok, "gp")) mask |= (1U << 13);
		else if (!strcasecmp(tok, "pf")) mask |= (1U << 14);
		else if (!strcasecmp(tok, "mf")) mask |= (1U << 16);
		else if (!strcasecmp(tok, "ac")) mask |= (1U << 17);
		else if (!strcasecmp(tok, "triple") || !strcasecmp(tok, "tf"))
			triple = true;
		else {
			uint32_t vec = 0;
			if (z86_dbg_parse_u32(tok, &vec) != 0 || vec >= 32U)
				return -1;
			mask |= (1U << vec);
		}
	}
	*mask_out = mask;
	*triple_out = triple;
	return 0;
}

static inline uint32_t read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

/* 32-bit IA-32 two-level (4 KiB + 4 MiB PSE) page-table walker. */
int z86_dbg_walk_pt32(const uint8_t *ram, size_t ram_size,
		      uint32_t cr3, bool pse, uint32_t vaddr,
		      struct z86_ptw_result *res)
{
	uint32_t pdi = (vaddr >> 22) & 0x3ffU;
	uint32_t pti = (vaddr >> 12) & 0x3ffU;
	uint32_t pde_phys = (cr3 & 0xfffff000U) + (pdi * 4U);
	uint32_t pde, pte_phys, pte;

	if (!ram || !res)
		return -1;
	memset(res, 0, sizeof(*res));
	res->pde_phys = pde_phys;
	if ((size_t)pde_phys + 4U > ram_size)
		return -1;
	pde = read_le32(ram + pde_phys);
	res->pde = pde;
	if (!(pde & 1U)) {
		res->present = false;
		return 0;
	}
	if (pse && (pde & 0x80U)) {
		uint32_t off = vaddr & 0x003fffffU;
		res->present = true;
		res->large_4m = true;
		res->paddr = (pde & 0xffc00000U) | off;
		res->page_rem = 0x00400000U - off;
		return 0;
	}
	pte_phys = (pde & 0xfffff000U) + (pti * 4U);
	res->pte_phys = pte_phys;
	if ((size_t)pte_phys + 4U > ram_size)
		return -1;
	pte = read_le32(ram + pte_phys);
	res->pte = pte;
	if (!(pte & 1U)) {
		res->present = false;
		return 0;
	}
	res->present = true;
	res->large_4m = false;
	res->paddr = (pte & 0xfffff000U) | (vaddr & 0x00000fffU);
	res->page_rem = 0x00001000U - (vaddr & 0x00000fffU);
	return 0;
}

#ifndef Z86_DBG_NO_MAIN

static const char *halt_reason_name(unsigned reason)
{
	static const char *const names[] = {
		"none",
		"manual_halt",
		"step_cycles",
		"step_inst",
		"step_inst_timeout",
		"bp0",
		"bp1",
		"watchdog",
		"exception",
		"triple_fault",
	};
	if (reason < sizeof(names) / sizeof(names[0]))
		return names[reason];
	return "unknown";
}

static const char *exc_vec_name(unsigned vec)
{
	static const char *const names[32] = {
		"#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
		"#DF", "CSO", "#TS", "#NP", "#SS", "#GP", "#PF", "res15",
		"#MF", "#AC", "#MC", "#XM", "#VE", "#CP", "r22", "r23",
		"r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31",
	};
	if (vec < 32U)
		return names[vec];
	return "IRQ/SW";
}

struct dbg_ctx {
	int                fd;
	bool               is_uio;
	int                uio_index;
	volatile uint32_t *regs;
	size_t             regs_map_size;
	uint8_t           *ram;
	size_t             ram_size;
	uint64_t           dma_base;
};

static uint32_t dbg_read_sel(volatile uint32_t *regs, unsigned sel)
{
	reg_write(regs, REG_DBG_SEL, sel & 0x1fU);
	/* Dummy readback guarantees the registered aclk capture has settled. */
	(void)reg_read(regs, REG_DBG_SEL);
	return reg_read(regs, REG_DBG_DATA);
}

static int read_uio_map_size(int idx, unsigned map, size_t *size_out)
{
	char path[256], text[64], *end = NULL;
	unsigned long long v;
	FILE *f;

	snprintf(path, sizeof(path), "/sys/class/uio/uio%d/maps/map%u/size",
		 idx, map);
	f = fopen(path, "r");
	if (!f)
		return -1;
	if (!fgets(text, sizeof(text), f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	errno = 0;
	v = strtoull(text, &end, 0);
	if (errno || end == text)
		return -1;
	*size_out = (size_t)v;
	return 0;
}

static int dbg_open(struct dbg_ctx *ctx, const char *uio_override,
		    uint64_t phys_override, bool need_ram)
{
	long page_size = sysconf(_SC_PAGESIZE);
	char uio_path[64] = {0};
	uint32_t magic, abi, status;

	memset(ctx, 0, sizeof(*ctx));
	ctx->fd = -1;
	ctx->regs = MAP_FAILED;
	ctx->ram = MAP_FAILED;

	if (phys_override == 0) {
		if (uio_override) {
			snprintf(uio_path, sizeof(uio_path), "%s", uio_override);
			ctx->uio_index = -1;
			(void)sscanf(uio_override, "/dev/uio%d", &ctx->uio_index);
			ctx->is_uio = true;
		} else if (z86_find_uio(uio_path, sizeof(uio_path), &ctx->uio_index) == 0) {
			ctx->is_uio = true;
		}
	}

	if (ctx->is_uio) {
		ctx->fd = open(uio_path, O_RDWR | O_SYNC);
		if (ctx->fd >= 0) {
			ctx->regs_map_size = (size_t)page_size;
			ctx->regs = mmap(NULL, ctx->regs_map_size,
					 PROT_READ | PROT_WRITE, MAP_SHARED,
					 ctx->fd, 0);
			if (ctx->regs == MAP_FAILED) {
				close(ctx->fd);
				ctx->fd = -1;
				ctx->is_uio = false;
			}
		} else {
			ctx->is_uio = false;
		}
	}

	if (!ctx->is_uio) {
		uint64_t base = phys_override ? phys_override : DEFAULT_REGS_PHYS;
		ctx->fd = open("/dev/mem", O_RDWR | O_SYNC);
		if (ctx->fd < 0) {
			perror("open /dev/uio or /dev/mem");
			return -1;
		}
		ctx->regs_map_size = (size_t)page_size;
		ctx->regs = mmap(NULL, ctx->regs_map_size,
				 PROT_READ | PROT_WRITE, MAP_SHARED,
				 ctx->fd, (off_t)base);
		if (ctx->regs == MAP_FAILED) {
			perror("mmap /dev/mem regs");
			close(ctx->fd);
			ctx->fd = -1;
			return -1;
		}
	}

	magic = reg_read(ctx->regs, REG_MAGIC);
	abi = reg_read(ctx->regs, REG_ABI);
	if (magic != Z86_MAGIC) {
		fprintf(stderr, "z86 magic mismatch (got 0x%08x, expected 0x%08x)\n",
			magic, Z86_MAGIC);
		return -1;
	}
	if (abi < ABI_VERSION_DBG) {
		fprintf(stderr, "bitstream ABI 0x%08x lacks BUFGCE hardware debugger (need >= 0x%08x)\n",
			abi, ABI_VERSION_DBG);
		return -1;
	}
	status = reg_read(ctx->regs, REG_DBG_STATUS);
	if (!(status & DBG_ST_PRESENT)) {
		fprintf(stderr, "bitstream was built with ENABLE_HW_DEBUG=0\n");
		return -1;
	}

	ctx->dma_base = ((uint64_t)(reg_read(ctx->regs, REG_BASE_HI) & 0xffU) << 32) |
			reg_read(ctx->regs, REG_BASE_LO);
	ctx->ram_size = reg_read(ctx->regs, REG_SIZE);

	if (need_ram) {
		if (ctx->ram_size == 0) {
			fprintf(stderr, "guest CMA buffer not configured (REG_SIZE=0)\n");
			return -1;
		}
		if (ctx->is_uio) {
			size_t map1_sz = ctx->ram_size;
			if (ctx->uio_index >= 0)
				(void)read_uio_map_size(ctx->uio_index, 1, &map1_sz);
			ctx->ram_size = map1_sz;
			ctx->ram = mmap(NULL, ctx->ram_size, PROT_READ,
					MAP_SHARED, ctx->fd, page_size);
		} else {
			if (ctx->dma_base == 0) {
				fprintf(stderr, "guest CMA base is 0; cannot map guest RAM\n");
				return -1;
			}
			ctx->ram = mmap(NULL, ctx->ram_size, PROT_READ,
					MAP_SHARED, ctx->fd, (off_t)ctx->dma_base);
		}
		if (ctx->ram == MAP_FAILED) {
			perror("mmap guest RAM");
			return -1;
		}
	}
	return 0;
}

static void dbg_close(struct dbg_ctx *ctx)
{
	if (ctx->ram != MAP_FAILED && ctx->ram != NULL)
		munmap(ctx->ram, ctx->ram_size);
	if (ctx->regs != MAP_FAILED && ctx->regs != NULL)
		munmap((void *)ctx->regs, ctx->regs_map_size);
	if (ctx->fd >= 0)
		close(ctx->fd);
}

static int wait_for_halt(volatile uint32_t *regs, unsigned timeout_ms,
			 uint32_t *status_out)
{
	for (unsigned i = 0; i < timeout_ms * 10U; i++) {
		uint32_t st = reg_read(regs, REG_DBG_STATUS);
		if (st & DBG_ST_HALTED) {
			if (status_out)
				*status_out = st;
			return 0;
		}
		usleep(100);
	}
	if (status_out)
		*status_out = reg_read(regs, REG_DBG_STATUS);
	return -1;
}

static void print_bp_line(int idx, uint32_t eip, uint32_t ctrl)
{
	bool en = (ctrl >> 16) & 1U;
	bool wild = (ctrl >> 17) & 1U;
	bool fetch = (ctrl >> 18) & 1U;
	uint16_t cs = (uint16_t)(ctrl & 0xffffU);

	if (!en) {
		printf("  BP%d: off\n", idx);
	} else if (wild) {
		printf("  BP%d: *:%08x (%s)\n", idx, eip, fetch ? "fetch" : "retire");
	} else {
		printf("  BP%d: %04x:%08x (%s)\n", idx, cs, eip, fetch ? "fetch" : "retire");
	}
}

static void cmd_status(struct dbg_ctx *ctx)
{
	volatile uint32_t *r = ctx->regs;
	uint32_t abi = reg_read(r, REG_ABI);
	uint32_t ctrl = reg_read(r, REG_CONTROL);
	uint32_t clk = reg_read(r, REG_CLOCK_HZ) & 0x0fffffffU;
	uint32_t dbg_ctrl = reg_read(r, REG_DBG_CTRL);
	uint32_t st = reg_read(r, REG_DBG_STATUS);
	uint32_t cs = reg_read(r, REG_CPU_CS) & 0xffffU;
	uint32_t eip = reg_read(r, REG_CPU_EIP);
	uint32_t mode = dbg_read_sel(r, SEL_MODE_EVENT);
	uint32_t cyc = dbg_read_sel(r, SEL_CYCLES);
	uint32_t ret = dbg_read_sel(r, SEL_RETIRED);
	uint32_t wd_lim = reg_read(r, REG_DBG_WATCHDOG);
	uint32_t wd_cnt = reg_read(r, REG_DBG_WD_COUNT);
	uint32_t tidx = reg_read(r, REG_DBG_TRACE_IDX);
	uint32_t exc_mask = reg_read(r, REG_DBG_EXC_MASK);
	uint32_t bus_st = reg_read(r, REG_BUS_STATUS);
	uint32_t l2_st = reg_read(r, REG_L2_STATUS);
	unsigned reason = (st >> 4) & 0xfU;
	unsigned last_vec = (st >> 8) & 0xffU;
	unsigned rd_inf = (st >> 16) & 0xfU;
	unsigned wr_inf = (st >> 20) & 0xfU;
	unsigned trace_depth = 1U << ((st >> 25) & 0x7fU);
	unsigned wr_ptr = (tidx >> 16) & 0x3ffU;
	bool wrapped = (tidx >> 31) & 1U;
	const char *state_str = !(ctrl & 1U) ? "RESET (run=0)" :
				(st & DBG_ST_HALTED) ? "HALTED" :
				(st & DBG_ST_DRAINING) ? "DRAINING" :
				(st & DBG_ST_STEPPING) ? "STEPPING" : "RUNNING";

	printf("z86-dbg status (ABI %u.%u, PL0 %.3f MHz)\n",
	       abi >> 16, abi & 0xffffU, (double)clk / 1e6);
	printf("  state:      %s  reason=%s (%u)  axi_idle=%u (rd=%u wr=%u)\n",
	       state_str, halt_reason_name(reason), reason,
	       (st & DBG_ST_AXI_IDLE) ? 1U : 0U, rd_inf, wr_inf);
	printf("  pc:         %04x:%08x  CPL=%u PE=%u PG=%u CODE32=%u STACK32=%u HLT=%u FLT=%u\n",
	       cs, eip, mode & 3U, (mode >> 2) & 1U, (mode >> 3) & 1U,
	       (mode >> 4) & 1U, (mode >> 5) & 1U, (mode >> 6) & 1U, (mode >> 7) & 1U);
	printf("  counters:   cycles=%" PRIu32 " retired=%" PRIu32 " ipc=%.3f last_vec=0x%02x (%s)\n",
	       cyc, ret, cyc ? (double)ret / (double)cyc : 0.0,
	       last_vec, exc_vec_name(last_vec));
	printf("  watchdog:   limit=%" PRIu32 " (%s)  stall_cnt=%" PRIu32 "  ignore_hlt=%u\n",
	       wd_lim, wd_lim ? "armed" : "off", wd_cnt,
	       (dbg_ctrl & DBG_CFG_WD_IGN_HLT) ? 1U : 0U);
	printf("  triggers:   exc_halt=%u mask=0x%08x  triple_halt=%u\n",
	       (dbg_ctrl & DBG_CFG_HALT_FAULT) ? 1U : 0U, exc_mask,
	       (dbg_ctrl & DBG_CFG_HALT_TRIPLE) ? 1U : 0U);
	print_bp_line(0, reg_read(r, REG_DBG_BP0_EIP), reg_read(r, REG_DBG_BP0_CTRL));
	print_bp_line(1, reg_read(r, REG_DBG_BP1_EIP), reg_read(r, REG_DBG_BP1_CTRL));
	printf("  trace:      %s mode=%s entries=%u/%u (wr_ptr=%u%s)\n",
	       (dbg_ctrl & DBG_CFG_TRACE_EN) ? "on" : "off",
	       (dbg_ctrl & DBG_CFG_TRACE_CYCLE) ? "cycle" : "retire",
	       wrapped ? trace_depth : wr_ptr, trace_depth,
	       wr_ptr, wrapped ? ", wrapped" : "");
	printf("  platform:   bus_status=0x%08x l2_status=0x%08x (%u KiB) dma=0x%" PRIx64 " (%zu MiB)\n",
	       bus_st, l2_st, l2_st >> 16, ctx->dma_base,
	       ctx->ram_size / (1024U * 1024U));
}

static void print_eflags_decoded(uint32_t f)
{
	printf("[%s%s%s%s%s%s%s%s%s%s%s%s IOPL=%u]",
	       (f & (1U << 0))  ? "CF " : "",
	       (f & (1U << 2))  ? "PF " : "",
	       (f & (1U << 4))  ? "AF " : "",
	       (f & (1U << 6))  ? "ZF " : "",
	       (f & (1U << 7))  ? "SF " : "",
	       (f & (1U << 8))  ? "TF " : "",
	       (f & (1U << 9))  ? "IF " : "",
	       (f & (1U << 10)) ? "DF " : "",
	       (f & (1U << 11)) ? "OF " : "",
	       (f & (1U << 14)) ? "NT " : "",
	       (f & (1U << 16)) ? "RF " : "",
	       (f & (1U << 17)) ? "VM " : "",
	       (f >> 12) & 3U);
}

static void print_cr0_decoded(uint32_t c)
{
	printf("[%s%s%s%s%s%s%s%s%s%s%s]",
	       (c & (1U << 0))  ? "PE " : "",
	       (c & (1U << 1))  ? "MP " : "",
	       (c & (1U << 2))  ? "EM " : "",
	       (c & (1U << 3))  ? "TS " : "",
	       (c & (1U << 4))  ? "ET " : "",
	       (c & (1U << 5))  ? "NE " : "",
	       (c & (1U << 16)) ? "WP " : "",
	       (c & (1U << 18)) ? "AM " : "",
	       (c & (1U << 29)) ? "NW " : "",
	       (c & (1U << 30)) ? "CD " : "",
	       (c & (1U << 31)) ? "PG"  : "");
}

static void cmd_regs(struct dbg_ctx *ctx)
{
	volatile uint32_t *r = ctx->regs;
	uint32_t eax = dbg_read_sel(r, SEL_EAX);
	uint32_t ecx = dbg_read_sel(r, SEL_ECX);
	uint32_t edx = dbg_read_sel(r, SEL_EDX);
	uint32_t ebx = dbg_read_sel(r, SEL_EBX);
	uint32_t esp = dbg_read_sel(r, SEL_ESP);
	uint32_t ebp = dbg_read_sel(r, SEL_EBP);
	uint32_t esi = dbg_read_sel(r, SEL_ESI);
	uint32_t edi = dbg_read_sel(r, SEL_EDI);
	uint32_t eip = dbg_read_sel(r, SEL_EIP);
	uint32_t efl = dbg_read_sel(r, SEL_EFLAGS);
	uint32_t cs_es = dbg_read_sel(r, SEL_CS_ES);
	uint32_t ds_ss = dbg_read_sel(r, SEL_DS_SS);
	uint32_t gs_fs = dbg_read_sel(r, SEL_GS_FS);
	uint32_t cs_base = dbg_read_sel(r, SEL_CS_BASE);
	uint32_t cr0 = dbg_read_sel(r, SEL_CR0);
	uint32_t cr2 = dbg_read_sel(r, SEL_CR2);
	uint32_t cr3 = dbg_read_sel(r, SEL_CR3);
	uint32_t cr4 = dbg_read_sel(r, SEL_CR4);
	uint32_t mode = dbg_read_sel(r, SEL_MODE_EVENT);

	printf("EAX=%08x  EBX=%08x  ECX=%08x  EDX=%08x\n", eax, ebx, ecx, edx);
	printf("ESI=%08x  EDI=%08x  EBP=%08x  ESP=%08x\n", esi, edi, ebp, esp);
	printf("EIP=%08x  EFLAGS=%08x ", eip, efl);
	print_eflags_decoded(efl);
	printf("\n");
	printf("CS=%04x (base=%08x)  DS=%04x  ES=%04x  FS=%04x  GS=%04x  SS=%04x\n",
	       cs_es >> 16, cs_base, ds_ss >> 16, cs_es & 0xffffU,
	       gs_fs & 0xffffU, gs_fs >> 16, ds_ss & 0xffffU);
	printf("CR0=%08x ", cr0);
	print_cr0_decoded(cr0);
	printf("\n");
	printf("CR2=%08x  CR3=%08x  CR4=%08x  CPL=%u CODE32=%u STACK32=%u\n",
	       cr2, cr3, cr4, mode & 3U, (mode >> 4) & 1U, (mode >> 5) & 1U);
}

static void cmd_pipe(struct dbg_ctx *ctx)
{
	volatile uint32_t *r = ctx->regs;
	uint32_t mode = dbg_read_sel(r, SEL_MODE_EVENT);
	uint32_t rob_st = dbg_read_sel(r, SEL_ROB_STATE);
	uint32_t rob_tags = dbg_read_sel(r, SEL_ROB_TAGS);
	uint32_t rob_flt = dbg_read_sel(r, SEL_ROB_FAULT);
	uint32_t rs_iss = dbg_read_sel(r, SEL_RS_ISSUE);
	uint32_t fe_ex = dbg_read_sel(r, SEL_FE_EXEC);
	uint32_t mob_st = dbg_read_sel(r, SEL_MOB_STATE);
	uint32_t d_addr = dbg_read_sel(r, SEL_D_ADDR);
	uint32_t mem_c = dbg_read_sel(r, SEL_MEM_CTRL);
	uint32_t fe_pc = dbg_read_sel(r, SEL_FE_PC);
	uint32_t cyc = dbg_read_sel(r, SEL_CYCLES);
	uint32_t ret = dbg_read_sel(r, SEL_RETIRED);
	uint32_t uops = dbg_read_sel(r, SEL_UOPS_RET);
	uint32_t rec = dbg_read_sel(r, SEL_RECOVERIES);
	uint32_t bus_st = reg_read(r, REG_BUS_STATUS);
	uint32_t l2_st = reg_read(r, REG_L2_STATUS);
	uint32_t l2_h = reg_read(r, REG_L2_HITS);
	uint32_t l2_m = reg_read(r, REG_L2_MISSES);

	printf("ROB:\n");
	printf("  head=%u tail=%u used=%u bias=%u any_fault=%u exec_idle=%u\n",
	       (rob_st >> 10) & 0x3fU, (rob_st >> 18) & 0x3fU,
	       (rob_st >> 2) & 0x3fU, (rob_st >> 26) & 0x3fU,
	       (rob_st >> 1) & 1U, rob_st & 1U);
	printf("  oldest_tag=0x%04x oldest_macro_tag=0x%04x oldest_fault=(v=%u tag=0x%04x)\n",
	       rob_tags & 0xffffU, rob_tags >> 16,
	       (rob_flt >> 8) & 1U, rob_flt >> 16);
	printf("  ret_pend=%u ret_data_pend=%u fault_req=%u assist=%u sw=%u replay=%u replay_ser=%u rel=%u\n",
	       (rob_flt >> 7) & 1U, (rob_flt >> 6) & 1U, (rob_flt >> 5) & 1U,
	       (rob_flt >> 4) & 1U, (rob_flt >> 3) & 1U, (rob_flt >> 2) & 1U,
	       (rob_flt >> 1) & 1U, rob_flt & 1U);
	printf("  halted=%u faulted=%u fault_vec=0x%02x event_busy=%u event_flush=%u event_deliv=%u ev_vec=0x%02x triple=%u\n",
	       (mode >> 6) & 1U, (mode >> 7) & 1U, (mode >> 16) & 0xffU,
	       (mode >> 9) & 1U, (mode >> 8) & 1U, (mode >> 10) & 1U,
	       (mode >> 24) & 0xffU, (mode >> 11) & 1U);

	printf("RS / MS / Frontend:\n");
	printf("  ms_uip=0x%04x ms_stop_target=0x%04x fe_pc=%08x\n",
	       rs_iss >> 16, fe_ex >> 16, fe_pc);
	printf("  rs_free0=%u issue_drained=%u serial=%u stream=%u md_res=%u md_rdy=%u fp_div_rdy=%u flags_busy=%u\n",
	       rs_iss & 1U, (rs_iss >> 14) & 1U, (rs_iss >> 13) & 1U,
	       (rs_iss >> 12) & 1U, (rs_iss >> 11) & 1U, (rs_iss >> 10) & 1U,
	       (rs_iss >> 9) & 1U, (rs_iss >> 8) & 1U);
	printf("  tag_drain=%u recov=%u dec_stream=%u ms_row_v=%u smc_busy=%u smc_st=%u\n",
	       (rs_iss >> 7) & 1U, (rs_iss >> 6) & 1U, (rs_iss >> 5) & 1U,
	       (rs_iss >> 4) & 1U, (rs_iss >> 3) & 1U, (rs_iss >> 1) & 3U);
	printf("  stop_fetch=%u bac_busy=%u wait_marks=%u win_req_v=%u dec_v0=%u exec_v=0x%02x st_held=%u sta_std_held=%u mr_drain=%u\n",
	       (fe_ex >> 12) & 1U, (fe_ex >> 11) & 1U, (fe_ex >> 10) & 1U,
	       (fe_ex >> 9) & 1U, (fe_ex >> 8) & 1U, (fe_ex >> 3) & 0x1fU,
	       (fe_ex >> 2) & 1U, (fe_ex >> 1) & 1U, fe_ex & 1U);

	printf("MOB / PMH / Memory / L2:\n");
	printf("  lb_used=%u (rdy=%u) sb_used=%u (senior=%u rdy=%u) mob_drained=%u restart_drained=%u\n",
	       (mob_st >> 8) & 0x3fU, (mob_st >> 7) & 1U,
	       (mob_st >> 16) & 0x3fU, (mob_st >> 24) & 0x3fU, (mob_st >> 6) & 1U,
	       (mob_st >> 5) & 1U, (mob_st >> 4) & 1U);
	printf("  pmh_busy=%u pmh_i=%u pmh_d0=%u pmh_d1=%u\n",
	       (mob_st >> 3) & 1U, (mob_st >> 2) & 1U,
	       (mob_st >> 1) & 1U, mob_st & 1U);
	printf("  d_addr=%08x d=(v=%u r=%u wr=%u io=%u byp=%u resp=%u) i_hi=%04x i=(v=%u r=%u resp=%u)\n",
	       d_addr, (mem_c >> 14) & 1U, (mem_c >> 13) & 1U, (mem_c >> 12) & 1U,
	       (mem_c >> 11) & 1U, (mem_c >> 10) & 1U, (mem_c >> 9) & 1U,
	       mem_c >> 16, (mem_c >> 8) & 1U, (mem_c >> 7) & 1U, (mem_c >> 6) & 1U);
	printf("  writes_drained=%u i_snoop_busy=%u mem_v=%u sta_v=%u addr_drain=%u seg_owned=%u\n",
	       (mem_c >> 5) & 1U, (mem_c >> 4) & 1U, (mem_c >> 3) & 1U,
	       (mem_c >> 2) & 1U, (mem_c >> 1) & 1U, mem_c & 1U);
	printf("  bus_status=0x%08x (cpu_idle=%u scanout_idle=%u) l2_status=0x%08x hits=%" PRIu32 " misses=%" PRIu32 "\n",
	       bus_st, bus_st & 1U, (bus_st >> 2) & 1U, l2_st, l2_h, l2_m);
	printf("Counters:\n");
	printf("  cycles=%" PRIu32 " retired=%" PRIu32 " uops_retired=%" PRIu32 " recoveries=%" PRIu32 "\n",
	       cyc, ret, uops, rec);
}

static void cmd_trace(struct dbg_ctx *ctx, int argc, char **argv)
{
	volatile uint32_t *r = ctx->regs;

	if (argc >= 1) {
		if (!strcmp(argv[0], "clear")) {
			reg_write(r, REG_DBG_CTRL, DBG_CMD_TRACE_CLEAR);
			printf("trace buffer cleared\n");
			return;
		}
		if (!strcmp(argv[0], "on") || !strcmp(argv[0], "off")) {
			uint32_t cfg = reg_read(r, REG_DBG_CTRL);
			if (!strcmp(argv[0], "on"))
				cfg |= DBG_CFG_TRACE_EN;
			else
				cfg &= ~DBG_CFG_TRACE_EN;
			reg_write(r, REG_DBG_CTRL, cfg | DBG_CFG_WRITE);
			printf("trace recording %s\n", argv[0]);
			return;
		}
		if (!strcmp(argv[0], "mode") && argc >= 2) {
			uint32_t cfg = reg_read(r, REG_DBG_CTRL);
			if (!strcmp(argv[1], "cyc") || !strcmp(argv[1], "cycle"))
				cfg |= DBG_CFG_TRACE_CYCLE;
			else if (!strcmp(argv[1], "ret") || !strcmp(argv[1], "retire"))
				cfg &= ~DBG_CFG_TRACE_CYCLE;
			else {
				fprintf(stderr, "trace mode must be 'retire' or 'cycle'\n");
				return;
			}
			reg_write(r, REG_DBG_CTRL, cfg | DBG_CFG_WRITE);
			printf("trace mode set to %s\n", argv[1]);
			return;
		}
	}

	uint32_t st = reg_read(r, REG_DBG_STATUS);
	uint32_t tidx = reg_read(r, REG_DBG_TRACE_IDX);
	unsigned depth = 1U << ((st >> 25) & 0x7fU);
	unsigned wr_ptr = (tidx >> 16) & 0x3ffU;
	bool wrapped = (tidx >> 31) & 1U;
	unsigned avail = wrapped ? depth : wr_ptr;
	uint32_t count = 32U;

	if (argc >= 1) {
		if (z86_dbg_parse_u32(argv[0], &count) != 0) {
			fprintf(stderr, "invalid trace count '%s'\n", argv[0]);
			return;
		}
	}
	if (count == 0 || count > avail)
		count = avail;
	if (avail == 0) {
		printf("(trace buffer empty)\n");
		return;
	}
	printf("Trace (%u of %u captured, oldest -> newest):\n", count, avail);
	printf("  %-5s %-13s %-5s %-12s %s\n", "IDX", "CS:EIP", "TYPE", "uIP/EVENT", "+CYC");
	unsigned start = (wr_ptr + depth - count) & (depth - 1U);
	for (unsigned i = 0; i < count; i++) {
		unsigned slot = (start + i) & (depth - 1U);
		reg_write(r, REG_DBG_TRACE_IDX, slot);
		(void)reg_read(r, REG_DBG_TRACE_IDX);
		uint32_t lo = reg_read(r, REG_DBG_TRACE_LO);
		uint32_t hi = reg_read(r, REG_DBG_TRACE_HI);
		uint32_t ex = reg_read(r, REG_DBG_TRACE_EXTRA);
		uint16_t cs = (uint16_t)(hi & 0xffffU);
		unsigned uip14 = (hi >> 16) & 0x3fffU;
		bool ev_flag = (hi >> 30) & 1U;
		bool cyc_flag = (hi >> 31) & 1U;
		unsigned delta = ex & 0xffU;

		if (ev_flag) {
			printf("  %-5u %04x:%08x %-5s EXC 0x%02x %-3s +%u%s\n",
			       slot, cs, lo, cyc_flag ? "CYC" : "EV ",
			       uip14 & 0xffU, exc_vec_name(uip14 & 0xffU),
			       delta, delta == 255U ? "+" : "");
		} else {
			printf("  %-5u %04x:%08x %-5s uIP 0x%04x   +%u%s\n",
			       slot, cs, lo, cyc_flag ? "CYC" : "RET",
			       uip14, delta, delta == 255U ? "+" : "");
		}
	}
}

static void hexdump(uint64_t addr_label, const uint8_t *buf, size_t len)
{
	for (size_t off = 0; off < len; off += 16) {
		size_t n = (len - off < 16) ? (len - off) : 16;
		printf("%08" PRIx64 ": ", addr_label + off);
		for (size_t i = 0; i < 16; i++) {
			if (i < n)
				printf("%02x ", buf[off + i]);
			else
				printf("   ");
			if (i == 7)
				printf(" ");
		}
		printf(" |");
		for (size_t i = 0; i < n; i++) {
			uint8_t c = buf[off + i];
			putchar((c >= 32 && c < 127) ? (int)c : '.');
		}
		printf("|\n");
	}
}

static void cmd_mem(struct dbg_ctx *ctx, uint32_t phys, uint32_t len)
{
	if (len == 0)
		len = 64;
	if ((uint64_t)phys >= ctx->ram_size) {
		fprintf(stderr, "phys 0x%08x outside mapped CMA (size 0x%zx)\n",
			phys, ctx->ram_size);
		return;
	}
	if ((uint64_t)phys + len > ctx->ram_size)
		len = (uint32_t)(ctx->ram_size - phys);
	printf("Physical memory 0x%08x..0x%08x (DDR view; L1D/L2 may hold newer dirty lines):\n",
	       phys, phys + len - 1U);
	hexdump(phys, ctx->ram + phys, len);
}

static void cmd_vmem(struct dbg_ctx *ctx, const char *cr3_str,
		     uint32_t vaddr, uint32_t len)
{
	uint32_t cr3 = 0;
	bool pse = false;

	if (!strcasecmp(cr3_str, "auto") || !strcasecmp(cr3_str, "cr3")) {
		cr3 = dbg_read_sel(ctx->regs, SEL_CR3);
		uint32_t cr4 = dbg_read_sel(ctx->regs, SEL_CR4);
		pse = (cr4 & (1U << 4)) != 0;
	} else {
		if (z86_dbg_parse_u32(cr3_str, &cr3) != 0) {
			fprintf(stderr, "invalid CR3 '%s'\n", cr3_str);
			return;
		}
		uint32_t cr4 = dbg_read_sel(ctx->regs, SEL_CR4);
		pse = (cr4 & (1U << 4)) != 0;
	}
	if (len == 0)
		len = 64;

	uint32_t cur_v = vaddr;
	uint32_t rem = len;
	while (rem > 0) {
		struct z86_ptw_result r;
		if (z86_dbg_walk_pt32(ctx->ram, ctx->ram_size, cr3, pse, cur_v, &r) != 0) {
			fprintf(stderr, "vaddr 0x%08x: page table entry out of CMA bounds (cr3=0x%08x)\n",
				cur_v, cr3);
			return;
		}
		if (!r.present) {
			if (!(r.pde & 1U))
				printf("vaddr 0x%08x: NOT PRESENT at PDE[0x%08x]=0x%08x\n",
				       cur_v, r.pde_phys, r.pde);
			else
				printf("vaddr 0x%08x: NOT PRESENT at PTE[0x%08x]=0x%08x (PDE=0x%08x)\n",
				       cur_v, r.pte_phys, r.pte, r.pde);
			return;
		}
		uint32_t chunk = (rem < r.page_rem) ? rem : r.page_rem;
		if (r.large_4m) {
			printf("vaddr 0x%08x -> phys 0x%08x [4M PDE@%08x=%08x %c%c%c%c]\n",
			       cur_v, r.paddr, r.pde_phys, r.pde,
			       (r.pde & 2U) ? 'W' : 'R',
			       (r.pde & 4U) ? 'U' : 'S',
			       (r.pde & 0x20U) ? 'A' : '-',
			       (r.pde & 0x40U) ? 'D' : '-');
		} else {
			printf("vaddr 0x%08x -> phys 0x%08x [4K PDE@%08x=%08x PTE@%08x=%08x %c%c%c%c]\n",
			       cur_v, r.paddr, r.pde_phys, r.pde, r.pte_phys, r.pte,
			       (r.pte & 2U) ? 'W' : 'R',
			       (r.pte & 4U) ? 'U' : 'S',
			       (r.pte & 0x20U) ? 'A' : '-',
			       (r.pte & 0x40U) ? 'D' : '-');
		}
		if ((uint64_t)r.paddr + chunk > ctx->ram_size) {
			fprintf(stderr, "  translated phys 0x%08x outside CMA (size 0x%zx)\n",
				r.paddr, ctx->ram_size);
			return;
		}
		hexdump(cur_v, ctx->ram + r.paddr, chunk);
		cur_v += chunk;
		rem -= chunk;
	}
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [--uio /dev/uioX | --regs 0xA0040000] <command> [args...]\n"
		"\n"
		"Commands:\n"
		"  status                          Show halt/AXI/PC/trigger/trace summary\n"
		"  halt                            Drain AXI and freeze clk_cpu via BUFGCE\n"
		"  resume                          Resume clk_cpu\n"
		"  step [N]                        Step N clk_cpu cycles (default 1)\n"
		"  stepi [max_cycles]              Step 1 retired macro-instruction (default limit 65536)\n"
		"  regs                            Dump GPRs, EIP, EFLAGS, segments, CR0..CR4\n"
		"  pipe                            Dump ROB, RS/MS/FE, MOB/PMH, and L2 deadlock state\n"
		"  trace [N | clear | on | off | mode ret|cyc]\n"
		"                                  Dump or control 512-entry BRAM36 trace ring buffer\n"
		"  bp [<0|1> <cs:eip|*:eip|eip|off> [fetch]]\n"
		"                                  Show or set hardware PC breakpoint 0 or 1\n"
		"  watchdog <cycles|off> [ign_hlt] Arm retirement watchdog (supports k/m suffix)\n"
		"  exc <mask|pf,gp,df,triple|off>  Arm exception/fault/triple-fault halt trigger\n"
		"  mem <phys_addr> [len]           Hexdump guest physical RAM (default 64 bytes)\n"
		"  vmem <cr3|auto> <vaddr> [len]   Walk 32-bit IA-32 page tables and hexdump\n",
		prog);
}

int main(int argc, char **argv)
{
	const char *uio_override = NULL;
	uint64_t phys_override = 0;
	int argi = 1;

	while (argi < argc && argv[argi][0] == '-') {
		if (!strcmp(argv[argi], "-h") || !strcmp(argv[argi], "--help")) {
			usage(argv[0]);
			return 0;
		} else if (!strcmp(argv[argi], "--uio") && argi + 1 < argc) {
			uio_override = argv[++argi];
			argi++;
		} else if (!strcmp(argv[argi], "--regs") && argi + 1 < argc) {
			phys_override = strtoull(argv[++argi], NULL, 0);
			argi++;
		} else {
			usage(argv[0]);
			return 2;
		}
	}
	if (argi >= argc) {
		usage(argv[0]);
		return 2;
	}

	const char *cmd = argv[argi++];
	bool need_ram = (!strcmp(cmd, "mem") || !strcmp(cmd, "vmem"));
	struct dbg_ctx ctx;
	if (dbg_open(&ctx, uio_override, phys_override, need_ram) != 0)
		return 1;

	int rc = 0;
	if (!strcmp(cmd, "status")) {
		cmd_status(&ctx);
	} else if (!strcmp(cmd, "halt")) {
		uint32_t st = 0;
		reg_write(ctx.regs, REG_DBG_CTRL, DBG_CMD_HALT);
		if (wait_for_halt(ctx.regs, 1000, &st) != 0) {
			fprintf(stderr, "timed out waiting for halt (status=0x%08x, run=%u)\n",
				st, reg_read(ctx.regs, REG_CONTROL) & 1U);
			rc = 1;
		} else {
			printf("HALTED at %04x:%08x (reason=%s, cycles=%" PRIu32 ", retired=%" PRIu32 ")\n",
			       reg_read(ctx.regs, REG_CPU_CS) & 0xffffU,
			       reg_read(ctx.regs, REG_CPU_EIP),
			       halt_reason_name((st >> 4) & 0xfU),
			       dbg_read_sel(ctx.regs, SEL_CYCLES),
			       dbg_read_sel(ctx.regs, SEL_RETIRED));
		}
	} else if (!strcmp(cmd, "resume") || !strcmp(cmd, "run") || !strcmp(cmd, "cont")) {
		reg_write(ctx.regs, REG_DBG_CTRL, DBG_CMD_RESUME);
		printf("RESUMED\n");
	} else if (!strcmp(cmd, "step")) {
		uint32_t n = 1, st = 0;
		if (argi < argc && z86_dbg_parse_u32(argv[argi], &n) != 0) {
			fprintf(stderr, "invalid cycle count '%s'\n", argv[argi]);
			rc = 2;
			goto done;
		}
		if (!(reg_read(ctx.regs, REG_DBG_STATUS) & DBG_ST_HALTED)) {
			fprintf(stderr, "CPU must be halted before stepping (run 'z86-dbg halt')\n");
			rc = 1;
			goto done;
		}
		reg_write(ctx.regs, REG_DBG_STEP_CNT, n ? n : 1U);
		reg_write(ctx.regs, REG_DBG_CTRL, DBG_CMD_STEP_CYCLES);
		if (wait_for_halt(ctx.regs, 2000, &st) != 0) {
			fprintf(stderr, "step timed out (status=0x%08x)\n", st);
			rc = 1;
		} else {
			uint32_t rs_iss = dbg_read_sel(ctx.regs, SEL_RS_ISSUE);
			printf("STEP(%u) -> %04x:%08x uIP=0x%04x cycles=%" PRIu32 " retired=%" PRIu32 "\n",
			       n ? n : 1U,
			       reg_read(ctx.regs, REG_CPU_CS) & 0xffffU,
			       reg_read(ctx.regs, REG_CPU_EIP),
			       rs_iss >> 16,
			       dbg_read_sel(ctx.regs, SEL_CYCLES),
			       dbg_read_sel(ctx.regs, SEL_RETIRED));
		}
	} else if (!strcmp(cmd, "stepi")) {
		uint32_t limit = 65536U, st = 0;
		if (argi < argc && z86_dbg_parse_count(argv[argi], &limit) != 0) {
			fprintf(stderr, "invalid max cycle limit '%s'\n", argv[argi]);
			rc = 2;
			goto done;
		}
		if (!(reg_read(ctx.regs, REG_DBG_STATUS) & DBG_ST_HALTED)) {
			fprintf(stderr, "CPU must be halted before stepi (run 'z86-dbg halt')\n");
			rc = 1;
			goto done;
		}
		reg_write(ctx.regs, REG_DBG_STEP_CNT, limit);
		reg_write(ctx.regs, REG_DBG_CTRL, DBG_CMD_STEP_INST);
		if (wait_for_halt(ctx.regs, 2000, &st) != 0) {
			fprintf(stderr, "stepi timed out (status=0x%08x)\n", st);
			rc = 1;
		} else {
			unsigned reason = (st >> 4) & 0xfU;
			printf("STEPI (%s) -> %04x:%08x cycles=%" PRIu32 " retired=%" PRIu32 "\n",
			       halt_reason_name(reason),
			       reg_read(ctx.regs, REG_CPU_CS) & 0xffffU,
			       reg_read(ctx.regs, REG_CPU_EIP),
			       dbg_read_sel(ctx.regs, SEL_CYCLES),
			       dbg_read_sel(ctx.regs, SEL_RETIRED));
		}
	} else if (!strcmp(cmd, "regs")) {
		cmd_regs(&ctx);
	} else if (!strcmp(cmd, "pipe")) {
		cmd_pipe(&ctx);
	} else if (!strcmp(cmd, "trace")) {
		cmd_trace(&ctx, argc - argi, argv + argi);
	} else if (!strcmp(cmd, "bp")) {
		if (argi >= argc) {
			print_bp_line(0, reg_read(ctx.regs, REG_DBG_BP0_EIP),
				      reg_read(ctx.regs, REG_DBG_BP0_CTRL));
			print_bp_line(1, reg_read(ctx.regs, REG_DBG_BP1_EIP),
				      reg_read(ctx.regs, REG_DBG_BP1_CTRL));
		} else if (argi + 1 >= argc) {
			fprintf(stderr, "Usage: z86-dbg bp <0|1> <cs:eip|*:eip|eip|off> [fetch]\n");
			rc = 2;
		} else {
			uint32_t idx = 0;
			bool on_fetch = (argi + 2 < argc && !strcasecmp(argv[argi + 2], "fetch"));
			struct z86_bp_spec bp;
			if (z86_dbg_parse_u32(argv[argi], &idx) != 0 || idx > 1U) {
				fprintf(stderr, "breakpoint index must be 0 or 1\n");
				rc = 2;
				goto done;
			}
			if (z86_dbg_parse_bp(argv[argi + 1], on_fetch, &bp) != 0) {
				fprintf(stderr, "invalid breakpoint '%s'\n", argv[argi + 1]);
				rc = 2;
				goto done;
			}
			uint32_t ctrl = (uint32_t)bp.cs |
					(bp.enable ? (1U << 16) : 0U) |
					(bp.cs_wild ? (1U << 17) : 0U) |
					(bp.on_fetch ? (1U << 18) : 0U);
			reg_write(ctx.regs, idx ? REG_DBG_BP1_EIP : REG_DBG_BP0_EIP, bp.eip);
			reg_write(ctx.regs, idx ? REG_DBG_BP1_CTRL : REG_DBG_BP0_CTRL, ctrl);
			print_bp_line((int)idx, bp.eip, ctrl);
		}
	} else if (!strcmp(cmd, "watchdog")) {
		if (argi >= argc) {
			fprintf(stderr, "Usage: z86-dbg watchdog <cycles|off> [ign_hlt]\n");
			rc = 2;
		} else {
			uint32_t lim = 0;
			if (z86_dbg_parse_count(argv[argi], &lim) != 0) {
				fprintf(stderr, "invalid watchdog limit '%s'\n", argv[argi]);
				rc = 2;
				goto done;
			}
			reg_write(ctx.regs, REG_DBG_WATCHDOG, lim);
			if (argi + 1 < argc) {
				uint32_t cfg = reg_read(ctx.regs, REG_DBG_CTRL);
				if (!strcasecmp(argv[argi + 1], "ign_hlt"))
					cfg |= DBG_CFG_WD_IGN_HLT;
				else
					cfg &= ~DBG_CFG_WD_IGN_HLT;
				reg_write(ctx.regs, REG_DBG_CTRL, cfg | DBG_CFG_WRITE);
			}
			printf("watchdog %s (limit=%" PRIu32 " cycles)\n",
			       lim ? "armed" : "disabled", lim);
		}
	} else if (!strcmp(cmd, "exc")) {
		if (argi >= argc) {
			fprintf(stderr, "Usage: z86-dbg exc <mask|pf,gp,df,triple|off>\n");
			rc = 2;
		} else {
			uint32_t mask = 0;
			bool triple = false;
			if (z86_dbg_parse_exc_spec(argv[argi], &mask, &triple) != 0) {
				fprintf(stderr, "invalid exception spec '%s'\n", argv[argi]);
				rc = 2;
				goto done;
			}
			uint32_t cfg = reg_read(ctx.regs, REG_DBG_CTRL);
			if (mask)
				cfg |= DBG_CFG_HALT_FAULT;
			else
				cfg &= ~DBG_CFG_HALT_FAULT;
			if (triple)
				cfg |= DBG_CFG_HALT_TRIPLE;
			else
				cfg &= ~DBG_CFG_HALT_TRIPLE;
			reg_write(ctx.regs, REG_DBG_EXC_MASK, mask);
			reg_write(ctx.regs, REG_DBG_CTRL, cfg | DBG_CFG_WRITE);
			printf("exception trigger: mask=0x%08x (%s), triple_fault=%s\n",
			       mask, mask ? "on" : "off", triple ? "on" : "off");
		}
	} else if (!strcmp(cmd, "mem")) {
		uint32_t phys = 0, len = 64;
		if (argi >= argc || z86_dbg_parse_u32(argv[argi], &phys) != 0) {
			fprintf(stderr, "Usage: z86-dbg mem <phys_addr> [len]\n");
			rc = 2;
			goto done;
		}
		if (argi + 1 < argc && z86_dbg_parse_u32(argv[argi + 1], &len) != 0) {
			fprintf(stderr, "invalid length '%s'\n", argv[argi + 1]);
			rc = 2;
			goto done;
		}
		cmd_mem(&ctx, phys, len);
	} else if (!strcmp(cmd, "vmem")) {
		uint32_t vaddr = 0, len = 64;
		if (argi + 1 >= argc || z86_dbg_parse_u32(argv[argi + 1], &vaddr) != 0) {
			fprintf(stderr, "Usage: z86-dbg vmem <cr3|auto> <vaddr> [len]\n");
			rc = 2;
			goto done;
		}
		if (argi + 2 < argc && z86_dbg_parse_u32(argv[argi + 2], &len) != 0) {
			fprintf(stderr, "invalid length '%s'\n", argv[argi + 2]);
			rc = 2;
			goto done;
		}
		cmd_vmem(&ctx, argv[argi], vaddr, len);
	} else {
		fprintf(stderr, "unknown command '%s'\n", cmd);
		usage(argv[0]);
		rc = 2;
	}

done:
	dbg_close(&ctx);
	return rc;
}

#endif /* Z86_DBG_NO_MAIN */
