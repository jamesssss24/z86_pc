// SPDX-License-Identifier: MIT
/* Shared z86_control AXI-Lite MMIO register map and barrier-safe accessors. */
#ifndef Z86_REGS_H
#define Z86_REGS_H

#include <stdint.h>

#define Z86_MAGIC                 UINT32_C(0x5a383630)
#define ABI_VERSION_MIN           UINT32_C(0x00010009)
#define ABI_VERSION_CLK           UINT32_C(0x0001000a)
#define ABI_VERSION_DBG           UINT32_C(0x0001000b)

/* Core control, CMA window, and bus counters */
#define REG_MAGIC                 0x00U
#define REG_ABI                   0x04U
#define REG_CONTROL               0x08U
#define REG_BASE_LO               0x0cU
#define REG_BASE_HI               0x10U
#define REG_REQUESTS              0x14U
#define REG_READ_BEATS            0x18U
#define REG_STALLS                0x1cU
#define REG_ERRORS                0x20U
#define REG_SIZE                  0x24U
#define REG_BOOT_STATUS           0x28U
#define REG_CPU_CS                0x2cU
#define REG_CPU_EIP               0x30U

/* Management bus (IDE) and PS/2 */
#define REG_MGMT_STATUS           0x34U
#define REG_MGMT_ADDRESS          0x38U
#define REG_MGMT_WDATA            0x3cU
#define REG_MGMT_RDATA            0x40U
#define REG_MGMT_COMMAND          0x44U
#define REG_PS2_STATUS            0x48U
#define REG_KBD_DATA              0x4cU
#define REG_MOUSE_DATA            0x50U
#define REG_PS2_COMMAND           0x54U

/* DisplayPort / shared scanout and guest RAM size */
#define REG_VIDEO_CONTROL         0x58U
#define REG_VIDEO_SIZE            0x5cU
#define REG_VIDEO_FRAMES          0x60U
#define REG_VIDEO_WR_BURSTS       0x64U
#define REG_VIDEO_RD_BURSTS       0x68U
#define REG_VIDEO_WR_BEATS        0x6cU
#define REG_VIDEO_RD_BEATS        0x70U
#define REG_VIDEO_STALLS          0x74U
#define REG_VIDEO_ERRORS          0x78U
#define REG_GUEST_RAM             0x7cU
#define REG_VIDEO_SOURCE          0x80U
#define REG_VIDEO_LINE_REQUESTS   0x84U
#define REG_VIDEO_LINE_COMPLETIONS 0x88U
#define REG_VIDEO_NATIVE_FRAMES   0x8cU
#define REG_VIDEO_OUTSTANDING_HWM 0x90U

/* Hardware debugger trace window (ABI >= 1.11) */
#define REG_DBG_TRACE_IDX         0xa0U
#define REG_DBG_TRACE_LO          0xa4U
#define REG_DBG_TRACE_HI          0xa8U
#define REG_DBG_TRACE_EXTRA       0xacU

/* Bus/L2 status, audio, and PL0 clock */
#define REG_BUS_STATUS            0xb0U
#define REG_L2_HITS               0xb4U
#define REG_L2_MISSES             0xb8U
#define REG_L2_FILL_BEATS         0xbcU
#define REG_L2_STATUS             0xc0U
#define REG_AUDIO_CONTROL         0xc4U
#define REG_CLOCK_HZ              0xc8U

/* Hardware debugger control, breakpoints, and watchdog (ABI >= 1.11) */
#define REG_DBG_CTRL              0xd0U
#define REG_DBG_STATUS            0xd4U
#define REG_DBG_SEL               0xd8U
#define REG_DBG_DATA              0xdcU
#define REG_DBG_STEP_CNT          0xe0U
#define REG_DBG_WATCHDOG          0xe4U
#define REG_DBG_BP0_EIP           0xe8U
#define REG_DBG_BP0_CTRL          0xecU
#define REG_DBG_BP1_EIP           0xf0U
#define REG_DBG_BP1_CTRL          0xf4U
#define REG_DBG_EXC_MASK          0xf8U
#define REG_DBG_WD_COUNT          0xfcU

static inline uint32_t reg_read(volatile uint32_t *regs, unsigned offset)
{
	uint32_t value = regs[offset / 4U];
	__sync_synchronize();
	return value;
}

static inline void reg_write(volatile uint32_t *regs, unsigned offset,
			     uint32_t value)
{
	__sync_synchronize();
	regs[offset / 4U] = value;
	__sync_synchronize();
}

#endif
