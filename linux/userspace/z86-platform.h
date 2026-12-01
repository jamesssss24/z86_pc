// SPDX-License-Identifier: MIT
#ifndef Z86_PLATFORM_H
#define Z86_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Z86_DEFAULT_ROM_DIR     "/root/z86-pc"
#define Z86_DEFAULT_APP_DIR     "/lib/firmware/z86-pc"
#define Z86_DEFAULT_OVERLAY_DIR "/usr/share/z86-pc"
#define Z86_LOCK_PATH           "/run/z86-run.lock"

/* Parse a clock speed string: MHz (e.g. "100", "115", "133", "133.33", "133MHz")
 * or Hz (e.g. "115384613", "133332000", "100000000Hz").
 * Returns 0 on success (10 MHz .. 250 MHz), -1 on invalid syntax/range. */
int z86_parse_clock_spec(const char *spec, uint32_t *hz_out, bool *is_mhz_out);

/* Scan overlay_dir for pl0-<hz>.dtbo files and fill rates[] in ascending order.
 * Returns number of rates found (up to max_rates). */
size_t z86_scan_clock_overlays(const char *overlay_dir, uint32_t *rates,
			       size_t max_rates);

/* Resolve a clock spec against installed pl0-<hz>.dtbo overlays in overlay_dir.
 * Returns 0 and fills *rate_hz and path_out on match, -1 if no overlay matches. */
int z86_pick_clock_overlay(const char *overlay_dir, const char *spec,
			   uint32_t *rate_hz, char *path_out, size_t path_len);

/* Print installed clock overlays and the current PL0 clock rate. */
void z86_list_clocks(const char *overlay_dir);

/* Read /sys/kernel/debug/clk/pl0_ref/clk_rate (mounting debugfs if needed). */
int z86_read_pl0_hz(uint32_t *hz_out);

/* Apply pl0-<target_hz>.dtbo from overlay_dir via configfs. */
int z86_set_pl0_overlay(const char *overlay_dir, uint32_t target_hz);

/* Load FPGA overlay via configfs, optionally setting
 * PL0 clock to target_clock_hz (0 = keep current / default). */
int z86_fpga_load(uint32_t target_clock_hz, const char *overlay_dir);

/* Unload FPGA overlay, restore PL0 clock to ~100 MHz, and rebind DisplayPort. */
int z86_fpga_unload(const char *overlay_dir);

/* Print FPGA, PL0 clock, UIO, CMA, and DisplayPort status. */
void z86_fpga_status(const char *overlay_dir);

/* Locate the z86 UIO device under /sys/class/uio.
 * Returns 0 on success (optionally filling dev_out and *idx_out), -1 with
 * errno=ENODEV if not present. */
int z86_find_uio(char *dev_out, size_t dev_len, int *idx_out);

/* Auto-detect USB keyboard and mouse /dev/input/eventX via EVIOCGBIT. */
void z86_detect_input(char *kbd_out, size_t kbd_len,
		      char *mouse_out, size_t mouse_len);

#endif
