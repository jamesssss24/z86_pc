// SPDX-License-Identifier: MIT
#define Z86_DBG_NO_MAIN
#include "z86-dbg.c"

#include <assert.h>

static void write_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xffU);
	p[1] = (uint8_t)((v >> 8) & 0xffU);
	p[2] = (uint8_t)((v >> 16) & 0xffU);
	p[3] = (uint8_t)((v >> 24) & 0xffU);
}

int main(void)
{
	/* Breakpoint parser checks */
	struct z86_bp_spec bp;
	assert(z86_dbg_parse_bp("f000:fff0", false, &bp) == 0);
	assert(bp.enable && !bp.cs_wild && !bp.on_fetch && bp.cs == 0xf000 && bp.eip == 0xfff0);

	assert(z86_dbg_parse_bp("*:0010abcd", true, &bp) == 0);
	assert(bp.enable && bp.cs_wild && bp.on_fetch && bp.eip == 0x0010abcd);

	assert(z86_dbg_parse_bp("c0100000", false, &bp) == 0);
	assert(bp.enable && bp.cs_wild && !bp.on_fetch && bp.eip == 0xc0100000);

	assert(z86_dbg_parse_bp("off", false, &bp) == 0);
	assert(!bp.enable);

	assert(z86_dbg_parse_bp("10000:0", false, &bp) != 0);
	assert(z86_dbg_parse_bp(":1234", false, &bp) != 0);

	/* Watchdog / count parser checks */
	uint32_t cnt = 0;
	assert(z86_dbg_parse_count("off", &cnt) == 0 && cnt == 0);
	assert(z86_dbg_parse_count("500k", &cnt) == 0 && cnt == 500000U);
	assert(z86_dbg_parse_count("10m", &cnt) == 0 && cnt == 10000000U);
	assert(z86_dbg_parse_count("0x1000", &cnt) == 0 && cnt == 4096U);
	assert(z86_dbg_parse_count("bad", &cnt) != 0);

	/* Exception spec parser checks */
	uint32_t mask = 0;
	bool triple = false;
	assert(z86_dbg_parse_exc_spec("pf,gp,#df,triple", &mask, &triple) == 0);
	assert(mask == ((1U << 14) | (1U << 13) | (1U << 8)) && triple);
	assert(z86_dbg_parse_exc_spec("0x4040", &mask, &triple) == 0);
	assert(mask == 0x4040U && !triple);
	assert(z86_dbg_parse_exc_spec("off", &mask, &triple) == 0);
	assert(mask == 0 && !triple);
	assert(z86_dbg_parse_exc_spec("bogus", &mask, &triple) != 0);

	/* 32-bit IA-32 page-table walker checks (4 KiB + 4 MiB PSE) */
	size_t ram_sz = 16U * 1024U * 1024U;
	uint8_t *ram = calloc(1, ram_sz);
	assert(ram != NULL);

	uint32_t cr3 = 0x00100000U;
	uint32_t pt0 = 0x00101000U;
	/* Map vaddr 0xC0001234 (pdi=768, pti=1) -> phys 0x00205234 (4 KiB) */
	write_le32(ram + cr3 + 768U * 4U, pt0 | 0x07U);
	write_le32(ram + pt0 + 1U * 4U, 0x00205000U | 0x67U);
	/* Map vaddr 0x80567890 (pdi=513) -> phys 0x00400000 + 0x167890 (4 MiB PSE) */
	write_le32(ram + cr3 + 513U * 4U, 0x00400000U | 0xe3U);

	struct z86_ptw_result r;
	assert(z86_dbg_walk_pt32(ram, ram_sz, cr3, true, 0xc0001234U, &r) == 0);
	assert(r.present && !r.large_4m && r.paddr == 0x00205234U && r.page_rem == 0xdccU);

	assert(z86_dbg_walk_pt32(ram, ram_sz, cr3, true, 0x80567890U, &r) == 0);
	assert(r.present && r.large_4m && r.paddr == 0x00567890U && r.page_rem == (0x00400000U - 0x00167890U));

	/* Non-present PDE */
	assert(z86_dbg_walk_pt32(ram, ram_sz, cr3, true, 0x00004000U, &r) == 0);
	assert(!r.present);

	free(ram);
	printf("PASS test_z86_dbg\n");
	return 0;
}
