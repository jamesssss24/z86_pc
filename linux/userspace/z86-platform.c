// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include "z86-platform.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CONFIGFS_ROOT   "/sys/kernel/config"
#define OVERLAY_ROOT    "/sys/kernel/config/device-tree/overlays"
#define OVERLAY_APP     "/sys/kernel/config/device-tree/overlays/z86-pc"
#define OVERLAY_PL0     "/sys/kernel/config/device-tree/overlays/z86-pl0"
#define DEBUGFS_ROOT    "/sys/kernel/debug"
#define PL0_RATE_PATH   "/sys/kernel/debug/clk/pl0_ref/clk_rate"
#define DP_DEVICE       "fd4a0000.display"
#define DP_DEVICE_DIR   "/sys/bus/platform/devices/" DP_DEVICE

static int cmp_u32(const void *a, const void *b)
{
	uint32_t ua = *(const uint32_t *)a;
	uint32_t ub = *(const uint32_t *)b;
	return (ua > ub) - (ua < ub);
}

int z86_parse_clock_spec(const char *spec, uint32_t *hz_out, bool *is_mhz_out)
{
	char *end = NULL;
	double val;
	bool is_mhz = false;

	if (!spec || !*spec)
		return -1;
	errno = 0;
	val = strtod(spec, &end);
	if (errno || end == spec || !(val > 0.0))
		return -1;
	while (*end && isspace((unsigned char)*end))
		end++;
	if (*end == '\0') {
		is_mhz = (val <= 1000.0);
	} else if (!strcasecmp(end, "mhz") || !strcasecmp(end, "m")) {
		is_mhz = true;
	} else if (!strcasecmp(end, "hz")) {
		is_mhz = false;
	} else {
		return -1;
	}

	double hz = is_mhz ? (val * 1e6) : val;
	if (hz < 10000000.0 || hz > 250000000.0)
		return -1;
	if (hz_out)
		*hz_out = (uint32_t)llround(hz);
	if (is_mhz_out)
		*is_mhz_out = is_mhz;
	return 0;
}

size_t z86_scan_clock_overlays(const char *overlay_dir, uint32_t *rates,
			       size_t max_rates)
{
	DIR *dir;
	struct dirent *entry;
	size_t count = 0;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	dir = opendir(overlay_dir);
	if (!dir)
		return 0;
	while ((entry = readdir(dir)) != NULL) {
		unsigned long hz = 0;
		char suffix[16] = {0};
		if (sscanf(entry->d_name, "pl0-%lu%15s", &hz, suffix) != 2)
			continue;
		if (strcmp(suffix, ".dtbo") != 0)
			continue;
		if (hz < 10000000UL || hz > 250000000UL)
			continue;
		if (count < max_rates)
			rates[count++] = (uint32_t)hz;
	}
	closedir(dir);
	if (count > 1)
		qsort(rates, count, sizeof(rates[0]), cmp_u32);
	return count;
}

int z86_pick_clock_overlay(const char *overlay_dir, const char *spec,
			   uint32_t *rate_hz, char *path_out, size_t path_len)
{
	uint32_t want_hz = 0;
	bool is_mhz = false;
	uint32_t rates[64];
	size_t n, i;
	uint32_t best = 0;
	uint64_t best_diff = UINT64_MAX;
	uint64_t max_diff;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (z86_parse_clock_spec(spec, &want_hz, &is_mhz) != 0)
		return -1;
	n = z86_scan_clock_overlays(overlay_dir, rates,
				    sizeof(rates) / sizeof(rates[0]));
	if (n == 0)
		return -1;
	max_diff = is_mhz ? 4500000ULL : 1000ULL;
	for (i = 0; i < n; i++) {
		uint64_t diff = rates[i] > want_hz ?
				(uint64_t)(rates[i] - want_hz) :
				(uint64_t)(want_hz - rates[i]);
		if (diff < best_diff) {
			best_diff = diff;
			best = rates[i];
		}
	}
	if (best_diff > max_diff)
		return -1;
	if (rate_hz)
		*rate_hz = best;
	if (path_out && path_len > 0)
		snprintf(path_out, path_len, "%s/pl0-%u.dtbo",
			 overlay_dir, best);
	return 0;
}

static bool dir_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool file_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool link_exists(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

static void ensure_fs_mounted(const char *target, const char *fstype,
			      const char *probe)
{
	if (access(probe, F_OK) == 0)
		return;
	(void)mount("none", target, fstype, 0, NULL);
}

int z86_read_pl0_hz(uint32_t *hz_out)
{
	FILE *f;
	unsigned long measured = 0;

	ensure_fs_mounted(DEBUGFS_ROOT, "debugfs", PL0_RATE_PATH);
	f = fopen(PL0_RATE_PATH, "r");
	if (!f)
		return -1;
	if (fscanf(f, "%lu", &measured) != 1 ||
	    measured < 10000000UL || measured > 250000000UL) {
		fclose(f);
		return -1;
	}
	fclose(f);
	if (hz_out)
		*hz_out = (uint32_t)measured;
	return 0;
}

void z86_list_clocks(const char *overlay_dir)
{
	uint32_t rates[64];
	uint32_t cur = 0;
	size_t n, i;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (z86_read_pl0_hz(&cur) == 0)
		printf("Current PL0 clock: %.3f MHz (%u Hz)\n",
		       (double)cur / 1e6, cur);
	else
		printf("Current PL0 clock: unavailable\n");
	n = z86_scan_clock_overlays(overlay_dir, rates,
				    sizeof(rates) / sizeof(rates[0]));
	if (n == 0) {
		printf("Installed PL0 overlays (%s): none\n", overlay_dir);
		return;
	}
	printf("Installed PL0 overlays (%s):\n", overlay_dir);
	for (i = 0; i < n; i++)
		printf("  %6.2f MHz  (%u Hz)  pl0-%u.dtbo\n",
		       (double)rates[i] / 1e6, rates[i], rates[i]);
}

static int write_text_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY);
	size_t len = strlen(text);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, text, len);
	close(fd);
	return (n == (ssize_t)len) ? 0 : -1;
}

static int read_text_line(const char *path, char *buf, size_t len)
{
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f)
		return -1;
	if (!fgets(buf, (int)len, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = '\0';
	return 0;
}

static int copy_file_to_path(const char *src_path, const char *dst_path)
{
	int in_fd = open(src_path, O_RDONLY);
	int out_fd = -1;
	uint8_t buf[65536];
	ssize_t n;
	int ret = -1;

	if (in_fd < 0)
		return -1;
	out_fd = open(dst_path, O_WRONLY);
	if (out_fd < 0)
		goto out;
	while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
		ssize_t done = 0;
		while (done < n) {
			ssize_t w = write(out_fd, buf + done, (size_t)(n - done));
			if (w <= 0)
				goto out;
			done += w;
		}
	}
	if (n == 0)
		ret = 0;
out:
	if (out_fd >= 0)
		close(out_fd);
	close(in_fd);
	return ret;
}

static int run_cmd(char *const argv[])
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		execvp(argv[0], argv);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

static bool pl0_near(uint32_t a, uint32_t b)
{
	uint32_t d = (a > b) ? (a - b) : (b - a);
	return d <= 1000U;
}

int z86_set_pl0_overlay(const char *overlay_dir, uint32_t target_hz)
{
	char dtbo_path[PATH_MAX];
	char status_buf[64] = {0};
	uint32_t now = 0;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (z86_read_pl0_hz(&now) == 0 && pl0_near(now, target_hz))
		return 0;
	snprintf(dtbo_path, sizeof(dtbo_path), "%s/pl0-%u.dtbo",
		 overlay_dir, target_hz);
	if (!file_exists(dtbo_path)) {
		fprintf(stderr, "Missing PL0 overlay: %s\n", dtbo_path);
		return -1;
	}
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);
	if (dir_exists(OVERLAY_PL0))
		(void)rmdir(OVERLAY_PL0);
	if (mkdir(OVERLAY_PL0, 0755) != 0) {
		perror("mkdir " OVERLAY_PL0);
		return -1;
	}
	if (copy_file_to_path(dtbo_path, OVERLAY_PL0 "/dtbo") != 0) {
		perror("apply PL0 overlay");
		(void)rmdir(OVERLAY_PL0);
		return -1;
	}
	(void)read_text_line(OVERLAY_PL0 "/status", status_buf,
			     sizeof(status_buf));
	(void)rmdir(OVERLAY_PL0);
	if (strcmp(status_buf, "applied") != 0) {
		fprintf(stderr, "PL0 overlay %s did not apply (status=%s)\n",
			dtbo_path, status_buf[0] ? status_buf : "unknown");
		return -1;
	}
	if (z86_read_pl0_hz(&now) == 0 && !pl0_near(now, target_hz)) {
		fprintf(stderr, "PL0 clock is %u Hz after applying %u Hz overlay\n",
			now, target_hz);
		return -1;
	}
	return 0;
}

static int unbind_dp(void)
{
	char link_path[PATH_MAX];
	char driver_path[PATH_MAX];
	char unbind_path[PATH_MAX + 16];

	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (!link_exists(link_path))
		return 0;
	if (!realpath(link_path, driver_path))
		return -1;
	snprintf(unbind_path, sizeof(unbind_path), "%s/unbind", driver_path);
	return write_text_file(unbind_path, DP_DEVICE);
}

static int bind_dp(void)
{
	static const char *const drivers[] = {
		"/sys/bus/platform/drivers/zynqmp-dpsub",
		"/sys/bus/platform/drivers/zynqmp-display",
	};
	char link_path[PATH_MAX];
	char bind_path[PATH_MAX];
	size_t i;

	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (link_exists(link_path))
		return 0;
	for (i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
		if (!dir_exists(drivers[i]))
			continue;
		snprintf(bind_path, sizeof(bind_path), "%s/bind", drivers[i]);
		return write_text_file(bind_path, DP_DEVICE);
	}
	fprintf(stderr, "Cannot find the ZynqMP DisplayPort driver.\n");
	return -1;
}

static void restore_console(void)
{
	const char *blank = "/sys/class/graphics/fb0/blank";
	int i;

	for (i = 0; i < 50; i++) {
		if (access(blank, W_OK) == 0)
			break;
		usleep(100000);
	}
	if (access(blank, W_OK) == 0)
		(void)write_text_file(blank, "0");
}

int z86_find_uio(char *dev_out, size_t dev_len, int *idx_out)
{
	DIR *dir = opendir("/sys/class/uio");
	struct dirent *entry;

	if (!dir)
		return -1;
	while ((entry = readdir(dir)) != NULL) {
		char path[PATH_MAX], name[64];
		int idx = -1;
		char extra = '\0';
		if (sscanf(entry->d_name, "uio%d%c", &idx, &extra) != 1 || idx < 0)
			continue;
		snprintf(path, sizeof(path), "/sys/class/uio/uio%d/name", idx);
		if (read_text_line(path, name, sizeof(name)) == 0 &&
		    strcmp(name, "z86") == 0) {
			if (dev_out && dev_len > 0)
				snprintf(dev_out, dev_len, "/dev/uio%d", idx);
			if (idx_out)
				*idx_out = idx;
			closedir(dir);
			return 0;
		}
	}
	closedir(dir);
	errno = ENODEV;
	return -1;
}

static bool use_configfs_backend(void)
{
	return file_exists(Z86_DEFAULT_APP_DIR "/z86_pc.bit.bin") &&
	       file_exists(Z86_DEFAULT_APP_DIR "/z86_pc.dtbo");
}

static bool wait_for_uio(void)
{
	int i;

	for (i = 0; i < 20; i++) {
		if (z86_find_uio(NULL, 0, NULL) == 0)
			return true;
		usleep(250000);
	}
	return z86_find_uio(NULL, 0, NULL) == 0;
}

int z86_fpga_load(uint32_t target_clock_hz, const char *overlay_dir)
{
	char *modprobe_argv[] = { "modprobe", "z86_uio", NULL };

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);

	if (use_configfs_backend()) {
		bool loaded = dir_exists(OVERLAY_APP);
		if (loaded) {
			if (target_clock_hz != 0 &&
			    z86_set_pl0_overlay(overlay_dir, target_clock_hz) != 0)
				return -1;
			(void)bind_dp();
			return wait_for_uio() ? 0 : -1;
		}
		(void)run_cmd(modprobe_argv);
		(void)unlink("/lib/firmware/z86_pc.bit.bin");
		if (symlink("z86-pc/z86_pc.bit.bin",
			    "/lib/firmware/z86_pc.bit.bin") != 0) {
			perror("symlink /lib/firmware/z86_pc.bit.bin");
			return -1;
		}
		if (unbind_dp() != 0)
			return -1;
		if (target_clock_hz != 0 &&
		    z86_set_pl0_overlay(overlay_dir, target_clock_hz) != 0) {
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (mkdir(OVERLAY_APP, 0755) != 0) {
			perror("mkdir " OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (copy_file_to_path(Z86_DEFAULT_APP_DIR "/z86_pc.dtbo",
				      OVERLAY_APP "/dtbo") != 0) {
			perror("apply " Z86_DEFAULT_APP_DIR "/z86_pc.dtbo");
			(void)rmdir(OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		char status_buf[64] = {0};
		(void)read_text_line(OVERLAY_APP "/status", status_buf,
				     sizeof(status_buf));
		if (strcmp(status_buf, "applied") != 0) {
			fprintf(stderr, "z86 FPGA overlay did not apply (%s)\n",
				status_buf);
			(void)rmdir(OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		if (bind_dp() != 0)
			return -1;
		if (!wait_for_uio()) {
			fprintf(stderr, "z86 UIO device did not appear after load\n");
			return -1;
		}
		return 0;
	}

	fprintf(stderr, "No z86 FPGA app found in %s.\n", Z86_DEFAULT_APP_DIR);
	return -1;
}

static void restore_default_pl0(const char *overlay_dir)
{
	uint32_t hz = 0;

	if (z86_pick_clock_overlay(overlay_dir, "100", &hz, NULL, 0) == 0)
		(void)z86_set_pl0_overlay(overlay_dir, hz);
}

int z86_fpga_unload(const char *overlay_dir)
{
	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);

	if (dir_exists(OVERLAY_APP)) {
		if (unbind_dp() != 0)
			return -1;
		if (rmdir(OVERLAY_APP) != 0) {
			perror("rmdir " OVERLAY_APP);
			(void)bind_dp();
			restore_console();
			return -1;
		}
		restore_default_pl0(overlay_dir);
		(void)bind_dp();
		restore_console();
		return 0;
	}

	(void)bind_dp();
	restore_console();
	return 0;
}

void z86_fpga_status(const char *overlay_dir)
{
	char buf[256] = {0};
	char uio_dev[64] = {0};
	uint32_t pl0_hz = 0;

	if (!overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;
	if (read_text_line("/proc/device-tree/model", buf, sizeof(buf)) == 0)
		printf("Board: %s\n", buf);
	ensure_fs_mounted(CONFIGFS_ROOT, "configfs", OVERLAY_ROOT);
	if (dir_exists(OVERLAY_APP) &&
	    read_text_line(OVERLAY_APP "/status", buf, sizeof(buf)) == 0) {
		printf("FPGA overlay: %s (configfs)\n", buf);
	} else if (z86_find_uio(NULL, 0, NULL) == 0) {
		printf("FPGA overlay: active\n");
	} else {
		printf("FPGA overlay: none\n");
	}
	if (z86_read_pl0_hz(&pl0_hz) == 0)
		printf("PL0 clock: %.3f MHz (%u Hz)\n",
		       (double)pl0_hz / 1e6, pl0_hz);
	else
		printf("PL0 clock: unavailable\n");
	if (z86_find_uio(uio_dev, sizeof(uio_dev), NULL) == 0) {
		printf("z86 controller: %s\n", uio_dev);
	} else {
		printf("z86 controller: unavailable\n");
	}
	FILE *mem = fopen("/proc/meminfo", "r");
	if (mem) {
		char line[128];
		while (fgets(line, sizeof(line), mem)) {
			unsigned long cma = 0;
			if (sscanf(line, "CmaFree: %lu kB", &cma) == 1) {
				printf("CMA free: %lu KiB\n", cma);
				break;
			}
		}
		fclose(mem);
	}
	char link_path[PATH_MAX], drv_path[PATH_MAX];
	snprintf(link_path, sizeof(link_path), "%s/driver", DP_DEVICE_DIR);
	if (link_exists(link_path) && realpath(link_path, drv_path)) {
		const char *base = strrchr(drv_path, '/');
		printf("DPSUB driver: %s\n", base ? base + 1 : drv_path);
	} else {
		printf("DPSUB driver: unbound\n");
	}
	z86_list_clocks(overlay_dir);
}

static bool test_bit(const unsigned long *bits, unsigned bit)
{
	const unsigned w = sizeof(unsigned long) * 8U;
	return (bits[bit / w] & (1UL << (bit % w))) != 0;
}

void z86_detect_input(char *kbd_out, size_t kbd_len,
		      char *mouse_out, size_t mouse_len)
{
	unsigned i;
	bool want_kbd = (kbd_out && kbd_len > 0 && kbd_out[0] == '\0');
	bool want_mouse = (mouse_out && mouse_len > 0 && mouse_out[0] == '\0');

	for (i = 0; i < 64 && (want_kbd || want_mouse); i++) {
		char path[64];
		unsigned long ev_bits[(EV_MAX + 63) / 64] = {0};
		unsigned long key_bits[(KEY_MAX + 63) / 64] = {0};
		unsigned long rel_bits[(REL_MAX + 63) / 64] = {0};
		int fd;

		snprintf(path, sizeof(path), "/dev/input/event%u", i);
		fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) {
			close(fd);
			continue;
		}
		if (test_bit(ev_bits, EV_KEY))
			(void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)),
				    key_bits);
		if (test_bit(ev_bits, EV_REL))
			(void)ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)),
				    rel_bits);
		close(fd);

		if (want_mouse && test_bit(ev_bits, EV_REL) &&
		    test_bit(rel_bits, REL_X) && test_bit(rel_bits, REL_Y) &&
		    test_bit(key_bits, BTN_LEFT)) {
			snprintf(mouse_out, mouse_len, "%s", path);
			want_mouse = false;
			continue;
		}
		if (want_kbd && test_bit(ev_bits, EV_KEY) &&
		    test_bit(key_bits, KEY_ESC) &&
		    test_bit(key_bits, KEY_ENTER) &&
		    test_bit(key_bits, KEY_A)) {
			snprintf(kbd_out, kbd_len, "%s", path);
			want_kbd = false;
		}
	}
}
