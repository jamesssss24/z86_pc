// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include "z86-ide.h"
#include "z86-input.h"
#include "z86-platform.h"
#include "z86_memory_map.h"
#include "z86_regs.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ROM_WINDOW_START 0x000a0000U
#define ROM_WINDOW_SIZE  0x00060000U
#define BOOT1_OFFSET     0x000c0000U
#define BOOT0_128_OFFSET 0x000e0000U
#define BOOT0_64_OFFSET  0x000f0000U

static volatile sig_atomic_t stopping;

static void signal_stop(int signo)
{
	(void)signo;
	stopping = 1;
}

static uint64_t monotonic_milliseconds(void)
{
	struct timespec now;

	if (clock_gettime(CLOCK_MONOTONIC, &now))
		return 0;
	return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int stop_and_drain(volatile uint32_t *regs)
{
	reg_write(regs, REG_VIDEO_CONTROL,
		  reg_read(regs, REG_VIDEO_CONTROL) & ~3U);
	reg_write(regs, REG_CONTROL, 0);
	/* Let the scanout CDC settle, then require consecutive idle samples. */
	unsigned idle_samples = 0;
	for (unsigned attempt = 0; attempt < 3000; ++attempt) {
		usleep(1000);
		if ((reg_read(regs, REG_BUS_STATUS) & 7U) == 7U) {
			if (++idle_samples == 2)
				return 0;
		} else {
			idle_samples = 0;
		}
	}
	fprintf(stderr, "AXI did not drain; do not unload/reconfigure the FPGA\n");
	return -1;
}

static int read_map_size(int index, unsigned map, size_t *size)
{
	char path[256], text[64], *end;
	unsigned long long value;
	FILE *file;

	snprintf(path, sizeof(path), "/sys/class/uio/uio%d/maps/map%u/size",
		 index, map);
	file = fopen(path, "r");
	if (!file)
		return -1;
	if (!fgets(text, sizeof(text), file)) {
		fclose(file);
		errno = EINVAL;
		return -1;
	}
	fclose(file);
	errno = 0;
	value = strtoull(text, &end, 0);
	if (errno || end == text || value > SIZE_MAX) {
		errno = EINVAL;
		return -1;
	}
	while (isspace((unsigned char)*end))
		end++;
	if (*end) {
		errno = EINVAL;
		return -1;
	}
	*size = (size_t)value;
	return 0;
}

static int load_file(const char *path, uint8_t *destination,
		     size_t expected_a, size_t expected_b, size_t *actual)
{
	struct stat st;
	ssize_t count;
	size_t done = 0;
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return -1;
	if (fstat(fd, &st)) {
		close(fd);
		return -1;
	}
	if (st.st_size < 0 || (size_t)st.st_size != expected_a) {
		if (!expected_b || (size_t)st.st_size != expected_b) {
			fprintf(stderr, "%s must be %zu%s bytes (is %jd)\n", path,
				expected_a, expected_b ? " or 131072" : "",
				(intmax_t)st.st_size);
			close(fd);
			errno = EINVAL;
			return -1;
		}
	}
	while (done < (size_t)st.st_size) {
		count = read(fd, destination + done, (size_t)st.st_size - done);
		if (count <= 0) {
			if (!count)
				errno = EIO;
			close(fd);
			return -1;
		}
		done += (size_t)count;
	}
	close(fd);
	*actual = done;
	return 0;
}

static void show_status(volatile uint32_t *regs, uint32_t status)
{
	static const char *const source_name[] = { "VGA", "packed", "reserved" };
	uint32_t management = reg_read(regs, REG_MGMT_STATUS);
	uint32_t ps2 = reg_read(regs, REG_PS2_STATUS);
	uint32_t video_size = reg_read(regs, REG_VIDEO_SIZE);
	uint32_t video_source = reg_read(regs, REG_VIDEO_SOURCE) & 3;

	printf("boot=%u bios=%u first=%u post=%02x cpu=%04x:%08x "
	       "requests=%" PRIu32 " reads=%" PRIu32 " stalls=%" PRIu32
	       " errors=%" PRIu32 " fdd=%u ide0=%u ide1=%u ps2=%08x\n",
	       status & 7, (status >> 3) & 1, (status >> 4) & 1,
	       (status >> 5) & 0xff, reg_read(regs, REG_CPU_CS) & 0xffff,
	       reg_read(regs, REG_CPU_EIP), reg_read(regs, REG_REQUESTS),
	       reg_read(regs, REG_READ_BEATS), reg_read(regs, REG_STALLS),
	       reg_read(regs, REG_ERRORS), (management >> 6) & 3,
	       management & 7, (management >> 3) & 7, ps2);
	printf("video=%ux%u frames=%" PRIu32 " scanout_bursts=%" PRIu32
	       " scanout_beats=%" PRIu32 " underflows=%" PRIu32
	       " errors=%" PRIu32 "\n",
	       (video_size & 0xfff) + 1, ((video_size >> 16) & 0xfff) + 1,
	       reg_read(regs, REG_VIDEO_FRAMES),
	       reg_read(regs, REG_VIDEO_RD_BURSTS),
	       reg_read(regs, REG_VIDEO_RD_BEATS),
	       reg_read(regs, REG_VIDEO_STALLS),
	       reg_read(regs, REG_VIDEO_ERRORS));
	printf("video_source=%s lines=%" PRIu32 "/%" PRIu32
	       " native_frames=%" PRIu32 " outstanding_hwm=%" PRIu32 "\n",
	       video_source < 3 ? source_name[video_source] : "invalid",
	       reg_read(regs, REG_VIDEO_LINE_COMPLETIONS),
	       reg_read(regs, REG_VIDEO_LINE_REQUESTS),
	       reg_read(regs, REG_VIDEO_NATIVE_FRAMES),
	       reg_read(regs, REG_VIDEO_OUTSTANDING_HWM));
	fflush(stdout);
}

static int ram_size_code(const char *text)
{
	static const char *const sizes[] = { "16", "32", "64", "128" };
	unsigned i;

	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		if (!strcmp(text, sizes[i]))
			return (int)i;
	return -1;
}

static int audio_boost_code(const char *text)
{
	static const char *const gains[] = { "1", "2", "4" };
	unsigned i;

	for (i = 0; i < sizeof(gains) / sizeof(gains[0]); i++)
		if (!strcmp(text, gains[i]))
			return (int)i;
	return -1;
}

struct uio_mgmt {
	volatile uint32_t *regs;
};

static int mgmt_wait_idle(struct uio_mgmt *mgmt)
{
	unsigned count;

	for (count = 0; count < 1000000; count++)
		if (!(reg_read(mgmt->regs, REG_MGMT_COMMAND) & 1))
			return 0;
	errno = ETIMEDOUT;
	return -1;
}

static int mgmt_read_word(void *context, uint16_t address, uint16_t *value)
{
	struct uio_mgmt *mgmt = context;

	if (mgmt_wait_idle(mgmt))
		return -1;
	reg_write(mgmt->regs, REG_MGMT_ADDRESS, address);
	reg_write(mgmt->regs, REG_MGMT_COMMAND, 1);
	if (mgmt_wait_idle(mgmt))
		return -1;
	*value = reg_read(mgmt->regs, REG_MGMT_RDATA);
	return 0;
}

static int mgmt_write_word(void *context, uint16_t address, uint16_t value)
{
	struct uio_mgmt *mgmt = context;

	if (mgmt_wait_idle(mgmt))
		return -1;
	reg_write(mgmt->regs, REG_MGMT_ADDRESS, address);
	reg_write(mgmt->regs, REG_MGMT_WDATA, value);
	reg_write(mgmt->regs, REG_MGMT_COMMAND, 2);
	return mgmt_wait_idle(mgmt);
}

static uint32_t ps2_status(void *context)
{
	struct uio_mgmt *mgmt = context;

	return reg_read(mgmt->regs, REG_PS2_STATUS);
}

static void ps2_write_keyboard(void *context, uint8_t value)
{
	struct uio_mgmt *mgmt = context;

	reg_write(mgmt->regs, REG_KBD_DATA, value);
}

static void ps2_write_mouse(void *context, uint8_t value)
{
	struct uio_mgmt *mgmt = context;

	reg_write(mgmt->regs, REG_MOUSE_DATA, value);
}

static void ps2_clear_host(void *context, unsigned mask)
{
	struct uio_mgmt *mgmt = context;

	reg_write(mgmt->regs, REG_PS2_COMMAND, mask);
}

static int acquire_lock(void)
{
	int fd = open(Z86_LOCK_PATH, O_CREAT | O_RDWR, 0600);

	if (fd < 0) {
		perror("open " Z86_LOCK_PATH);
		return -1;
	}
	if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
		fprintf(stderr, "Another z86-run instance is already running\n");
		close(fd);
		return -1;
	}
	return fd;
}

static pid_t start_drm(void)
{
	pid_t pid = fork();

	if (pid < 0) {
		perror("fork z86-drm");
		return -1;
	}
	if (pid == 0) {
		execlp("z86-drm", "z86-drm", "red", "1920x1080", (char *)NULL);
		perror("exec z86-drm");
		_exit(127);
	}
	return pid;
}

static void stop_drm(pid_t *drm_pid)
{
	int status = 0;

	if (*drm_pid <= 0)
		return;
	kill(*drm_pid, SIGTERM);
	while (waitpid(*drm_pid, &status, 0) < 0 && errno == EINTR)
		;
	*drm_pid = -1;
}

static int stop_guest_via_uio(void)
{
	char uio_path[64];
	int uio_index, fd;
	long page_size;
	volatile uint32_t *regs;
	int rc;

	if (z86_find_uio(uio_path, sizeof(uio_path), &uio_index) != 0)
		return 0;
	fd = open(uio_path, O_RDWR | O_SYNC);
	if (fd < 0)
		return -1;
	page_size = sysconf(_SC_PAGESIZE);
	regs = mmap(NULL, (size_t)page_size, PROT_READ | PROT_WRITE,
		    MAP_SHARED, fd, 0);
	if (regs == MAP_FAILED) {
		close(fd);
		return -1;
	}
	rc = stop_and_drain(regs);
	munmap((void *)regs, (size_t)page_size);
	close(fd);
	return rc;
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s [image.vhd] [options] [boot0.rom boot1.rom]\n"
		"  %s --status | --list-clocks | --rate <mhz|hz> | --load [--clock <mhz|hz>] | --stop | --unload\n"
		"\n"
		"Options:\n"
		"  --disk <image.vhd>       Attach IDE0 hard disk image (fixed or dynamic VHD)\n"
		"  -r, --read-only          Mount IDE0 read-only with RAM copy-on-write\n"
		"  --clock <mhz|hz>         Set PL0 FPGA clock via pl0-*.dtbo and program REG_CLOCK_HZ\n"
		"                           (e.g. 75, 79, 83, 100, 115, 120, 125, 133, 136, 150)\n"
		"  --clock-hz <hz>          Program REG_CLOCK_HZ explicitly (also applies overlay if present)\n"
		"  --ram-mb 16|32|64|128    Guest extended RAM size (default: 16)\n"
		"  --audio-boost 1|2|4      Audio gain multiplier (default: 1)\n"
		"  --rom-dir <dir>          ROM directory for boot0.rom/boot1.rom (default: $Z86_ROM_DIR or %s)\n"
		"  --keyboard <eventX>      USB keyboard evdev node (auto-detected if omitted)\n"
		"  --mouse <eventX>         USB mouse evdev node (auto-detected if omitted)\n"
		"  --headless               Do not start z86-drm DisplayPort scanout\n"
		"  --no-fpga                Attach to an already-loaded FPGA bitstream (do not load/unload)\n"
		"  --no-wait                Start CPU and exit without servicing IDE/PS2\n"
		"  --check                  Validate inputs/clock/ROMs and print resolved config without running\n"
		"  --ide-debug              Log IDE management transactions\n"
		"  --input-debug            Log PS/2 keyboard/mouse events\n"
		"\n"
		"Press Ctrl+Alt+Esc to stop the guest and return to the Linux console.\n",
		prog, prog, Z86_DEFAULT_ROM_DIR);
}

int main(int argc, char **argv)
{
	const char *rom_dir = getenv("Z86_ROM_DIR");
	const char *overlay_dir = getenv("Z86_OVERLAY_DIR");
	const char *boot0 = NULL, *boot1 = NULL;
	const char *disk = NULL;
	const char *keyboard = NULL, *mouse = NULL;
	const char *ram_mb = "16";
	const char *audio_boost = "1";
	const char *clock_spec = NULL;
	const char *rate_spec = NULL;
	char boot0_buf[PATH_MAX], boot1_buf[PATH_MAX];
	char auto_kbd[64] = {0}, auto_mouse[64] = {0};
	char overlay_path[PATH_MAX] = {0};
	uint32_t clock_hz = 0;
	uint32_t overlay_hz = 0;
	bool no_wait = false, stop_only = false, ide_debug = false, disk_readonly = false;
	bool input_debug = false, headless = false, no_fpga = false, check_only = false;
	bool do_status = false, do_list_clocks = false, do_load = false, do_unload = false;
	bool running = false, loaded_fpga = false;
	char uio_path[64];
	volatile uint32_t *regs = MAP_FAILED;
	uint8_t *memory = MAP_FAILED;
	uint32_t status = UINT32_MAX, next_status;
	uint64_t dma_base;
	size_t memory_size, boot0_size, boot1_size;
	long page_size;
	int fd = -1, lock_fd = -1, uio_index, i, result = 1;
	pid_t drm_pid = -1;
	uint64_t next_status_ms = 0;
	struct z86_ide *ide = NULL;
	struct z86_input *input = NULL;
	struct uio_mgmt mgmt;
	struct z86_mgmt_bus mgmt_bus;
	struct z86_ps2_bus ps2_bus;

	if (!rom_dir || !*rom_dir)
		rom_dir = Z86_DEFAULT_ROM_DIR;
	if (!overlay_dir || !*overlay_dir)
		overlay_dir = Z86_DEFAULT_OVERLAY_DIR;

	if (argc <= 1) {
		usage(argv[0]);
		return 0;
	}

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
			usage(argv[0]);
			return 0;
		} else if (!strcmp(argv[i], "--status")) {
			do_status = true;
		} else if (!strcmp(argv[i], "--list-clocks")) {
			do_list_clocks = true;
		} else if (!strcmp(argv[i], "--load")) {
			do_load = true;
		} else if (!strcmp(argv[i], "--unload")) {
			do_unload = true;
		} else if (!strcmp(argv[i], "--rate")) {
			if (++i == argc) {
				fprintf(stderr, "--rate requires a frequency (MHz or Hz)\n");
				return 2;
			}
			rate_spec = argv[i];
		} else if (!strcmp(argv[i], "--no-wait")) {
			no_wait = true;
		} else if (!strcmp(argv[i], "--stop")) {
			stop_only = true;
		} else if (!strcmp(argv[i], "--headless")) {
			headless = true;
		} else if (!strcmp(argv[i], "--no-fpga")) {
			no_fpga = true;
		} else if (!strcmp(argv[i], "--check")) {
			check_only = true;
		} else if (!strcmp(argv[i], "--ide-debug")) {
			ide_debug = true;
		} else if (!strcmp(argv[i], "--read-only") ||
			   !strcmp(argv[i], "--ro") || !strcmp(argv[i], "-r")) {
			disk_readonly = true;
		} else if (!strcmp(argv[i], "--input-debug")) {
			input_debug = true;
		} else if (!strcmp(argv[i], "--ram-mb")) {
			if (++i == argc || ram_size_code(argv[i]) < 0) {
				fprintf(stderr, "--ram-mb requires 16, 32, 64, or 128\n");
				return 2;
			}
			ram_mb = argv[i];
		} else if (!strcmp(argv[i], "--audio-boost")) {
			if (++i == argc || audio_boost_code(argv[i]) < 0) {
				fprintf(stderr, "--audio-boost requires 1, 2, or 4\n");
				return 2;
			}
			audio_boost = argv[i];
		} else if (!strcmp(argv[i], "--clock") ||
			   !strcmp(argv[i], "--clock-mhz")) {
			if (++i == argc) {
				fprintf(stderr, "--clock requires a frequency (e.g. 100, 115, 133)\n");
				return 2;
			}
			clock_spec = argv[i];
		} else if (!strcmp(argv[i], "--clock-hz")) {
			uint32_t parsed = 0;
			if (++i == argc ||
			    z86_parse_clock_spec(argv[i], &parsed, NULL) != 0) {
				fprintf(stderr, "--clock-hz must be between 10000000 and 250000000\n");
				return 2;
			}
			clock_hz = parsed;
			clock_spec = argv[i];
		} else if (!strcmp(argv[i], "--rom-dir")) {
			if (++i == argc) {
				fprintf(stderr, "--rom-dir requires a directory path\n");
				return 2;
			}
			rom_dir = argv[i];
		} else if (!strcmp(argv[i], "--disk")) {
			if (++i == argc) {
				fprintf(stderr, "--disk requires a .vhd path\n");
				return 2;
			}
			disk = argv[i];
		} else if (!strcmp(argv[i], "--keyboard")) {
			if (++i == argc) {
				fprintf(stderr, "--keyboard requires /dev/input/eventX\n");
				return 2;
			}
			keyboard = argv[i];
		} else if (!strcmp(argv[i], "--mouse")) {
			if (++i == argc) {
				fprintf(stderr, "--mouse requires /dev/input/eventX\n");
				return 2;
			}
			mouse = argv[i];
		} else if (argv[i][0] == '-') {
			usage(argv[0]);
			return 2;
		} else if (!disk && strstr(argv[i], ".vhd")) {
			disk = argv[i];
		} else if (!disk && !boot0 && i + 1 == argc) {
			disk = argv[i];
		} else if (!boot0) {
			boot0 = argv[i];
		} else if (!boot1) {
			boot1 = argv[i];
		} else {
			fprintf(stderr, "Unexpected positional argument: %s\n", argv[i]);
			return 2;
		}
	}

	if (do_list_clocks) {
		z86_list_clocks(overlay_dir);
		return 0;
	}
	if (do_status) {
		z86_fpga_status(overlay_dir);
		return 0;
	}
	if (rate_spec) {
		if (geteuid() != 0) {
			fprintf(stderr, "Run as root to change PL0 clock rate.\n");
			return 1;
		}
		if (z86_pick_clock_overlay(overlay_dir, rate_spec,
					   &overlay_hz, overlay_path,
					   sizeof(overlay_path)) != 0) {
			fprintf(stderr, "No PL0 overlay matches '%s' in %s.\n",
				rate_spec, overlay_dir);
			z86_list_clocks(overlay_dir);
			return 2;
		}
		lock_fd = acquire_lock();
		if (lock_fd < 0)
			return 1;
		result = z86_set_pl0_overlay(overlay_dir, overlay_hz) == 0 ? 0 : 1;
		if (result == 0)
			printf("PL0 clock set to %.3f MHz (%u Hz)\n",
			       (double)overlay_hz / 1e6, overlay_hz);
		close(lock_fd);
		return result;
	}
	if (do_unload) {
		if (geteuid() != 0) {
			fprintf(stderr, "Run as root to unload FPGA overlay.\n");
			return 1;
		}
		lock_fd = acquire_lock();
		if (lock_fd < 0)
			return 1;
		if (stop_guest_via_uio() != 0) {
			close(lock_fd);
			return 1;
		}
		result = z86_fpga_unload(overlay_dir) == 0 ? 0 : 1;
		close(lock_fd);
		return result;
	}

	if (clock_spec) {
		if (z86_pick_clock_overlay(overlay_dir, clock_spec,
					   &overlay_hz, overlay_path,
					   sizeof(overlay_path)) == 0) {
			if (clock_hz == 0)
				clock_hz = overlay_hz;
		} else if (!no_fpga && clock_hz == 0) {
			fprintf(stderr, "No PL0 overlay matches '--clock %s' in %s.\n",
				clock_spec, overlay_dir);
			z86_list_clocks(overlay_dir);
			return 2;
		}
	}

	if (do_load) {
		if (geteuid() != 0) {
			fprintf(stderr, "Run as root to load FPGA overlay.\n");
			return 1;
		}
		lock_fd = acquire_lock();
		if (lock_fd < 0)
			return 1;
		result = z86_fpga_load(overlay_hz, overlay_dir) == 0 ? 0 : 1;
		if (result == 0)
			z86_fpga_status(overlay_dir);
		close(lock_fd);
		return result;
	}

	if ((boot0 && !boot1) || (!boot0 && boot1)) {
		fprintf(stderr, "Specify both boot0.rom and boot1.rom (or use --rom-dir)\n");
		return 2;
	}
	if (!boot0) {
		snprintf(boot0_buf, sizeof(boot0_buf), "%s/boot0.rom", rom_dir);
		snprintf(boot1_buf, sizeof(boot1_buf), "%s/boot1.rom", rom_dir);
		boot0 = boot0_buf;
		boot1 = boot1_buf;
	}
	if ((disk || keyboard || mouse) && (stop_only || no_wait)) {
		fprintf(stderr, "Media/input options require the foreground service loop\n");
		return 2;
	}

	if (!stop_only && !no_wait && (!keyboard || !mouse)) {
		z86_detect_input(keyboard ? NULL : auto_kbd, sizeof(auto_kbd),
				 mouse ? NULL : auto_mouse, sizeof(auto_mouse));
		if (!keyboard && auto_kbd[0])
			keyboard = auto_kbd;
		if (!mouse && auto_mouse[0])
			mouse = auto_mouse;
	}

	if (check_only) {
		if (disk && access(disk, R_OK) != 0) {
			perror(disk);
			return 1;
		}
		if (access(boot0, R_OK) != 0) {
			perror(boot0);
			return 1;
		}
		if (access(boot1, R_OK) != 0) {
			perror(boot1);
			return 1;
		}
		printf("disk:     %s%s\n", disk ? disk : "(none)",
		       disk_readonly ? " (read-only COW)" : "");
		printf("roms:     %s, %s\n", boot0, boot1);
		printf("ram:      %s MiB\n", ram_mb);
		printf("audio:    %sx\n", audio_boost);
		if (overlay_hz)
			printf("clock:    %.3f MHz (%u Hz, %s)\n",
			       (double)overlay_hz / 1e6, overlay_hz, overlay_path);
		else if (clock_hz)
			printf("clock:    %.3f MHz (%u Hz, REG_CLOCK_HZ only)\n",
			       (double)clock_hz / 1e6, clock_hz);
		else
			printf("clock:    auto (from pl0_ref)\n");
		printf("keyboard: %s\n", keyboard ? keyboard : "(none)");
		printf("mouse:    %s\n", mouse ? mouse : "(none)");
		printf("display:  %s\n", headless ? "headless" : "z86-drm 1920x1080");
		return 0;
	}

	if (geteuid() != 0) {
		fprintf(stderr, "Run as root.\n");
		return 1;
	}

	if (!stop_only) {
		lock_fd = acquire_lock();
		if (lock_fd < 0)
			return 1;
		if (!no_fpga) {
			if (z86_fpga_load(overlay_hz, overlay_dir) != 0)
				goto out;
			loaded_fpga = true;
		} else if (overlay_hz != 0) {
			if (z86_set_pl0_overlay(overlay_dir, overlay_hz) != 0)
				goto out;
		}
	}

	if (z86_find_uio(uio_path, sizeof(uio_path), &uio_index)) {
		perror("z86 UIO device not found");
		goto out;
	}
	fd = open(uio_path, O_RDWR | O_SYNC);
	if (fd < 0) {
		perror(uio_path);
		goto out;
	}
	page_size = sysconf(_SC_PAGESIZE);
	regs = mmap(NULL, (size_t)page_size, PROT_READ | PROT_WRITE,
		    MAP_SHARED, fd, 0);
	if (regs == MAP_FAILED) {
		perror("mmap registers");
		goto out;
	}
	uint32_t abi = reg_read(regs, REG_ABI);
	if (reg_read(regs, REG_MAGIC) != Z86_MAGIC ||
	    abi < ABI_VERSION_MIN || abi > ABI_VERSION_DBG) {
		fprintf(stderr, "unsupported z86 PL ABI (0x%08x)\n", abi);
		goto out;
	}
	mgmt.regs = regs;
	mgmt_bus.context = &mgmt;
	mgmt_bus.read = mgmt_read_word;
	mgmt_bus.write = mgmt_write_word;
	ps2_bus.context = &mgmt;
	ps2_bus.status = ps2_status;
	ps2_bus.write_keyboard = ps2_write_keyboard;
	ps2_bus.write_mouse = ps2_write_mouse;
	ps2_bus.clear_host = ps2_clear_host;
	if (stop_and_drain(regs))
		goto out;
	if (stop_only) {
		printf("z86 and video stopped\n");
		result = 0;
		goto out;
	}
	reg_write(regs, REG_GUEST_RAM, (uint32_t)ram_size_code(ram_mb));
	reg_write(regs, REG_AUDIO_CONTROL,
		  (uint32_t)audio_boost_code(audio_boost));
	if ((reg_read(regs, REG_GUEST_RAM) & 3U) !=
	    (uint32_t)ram_size_code(ram_mb)) {
		fprintf(stderr, "failed to configure guest RAM size\n");
		goto out;
	}
	if ((reg_read(regs, REG_AUDIO_CONTROL) & 3U) !=
	    (uint32_t)audio_boost_code(audio_boost)) {
		fprintf(stderr, "failed to configure audio boost\n");
		goto out;
	}
	if (abi >= ABI_VERSION_CLK) {
		uint32_t measured = 0;
		if (z86_read_pl0_hz(&measured) == 0 && (clock_hz == 0 || overlay_hz != 0))
			clock_hz = measured;
		if (clock_hz != 0) {
			reg_write(regs, REG_CLOCK_HZ, clock_hz);
			if ((reg_read(regs, REG_CLOCK_HZ) & 0x0fffffffU) !=
			    (clock_hz & 0x0fffffffU)) {
				fprintf(stderr, "failed to configure PL clock rate\n");
				goto out;
			}
		}
		printf("PL clock: %.3f MHz (%u Hz)\n",
		       (double)(reg_read(regs, REG_CLOCK_HZ) & 0x0fffffffU) / 1e6,
		       reg_read(regs, REG_CLOCK_HZ) & 0x0fffffffU);
	}
	if (read_map_size(uio_index, 1, &memory_size)) {
		perror("read UIO CMA map size");
		goto out;
	}
	if (memory_size != Z86_CMA_SIZE ||
	    memory_size < ROM_WINDOW_START + ROM_WINDOW_SIZE ||
	    memory_size != reg_read(regs, REG_SIZE)) {
		fprintf(stderr, "invalid or inconsistent CMA allocation size\n");
		goto out;
	}
	memory = mmap(NULL, memory_size, PROT_READ | PROT_WRITE, MAP_SHARED,
		      fd, page_size);
	if (memory == MAP_FAILED) {
		perror("mmap CMA buffer");
		goto out;
	}
	memset(memory + ROM_WINDOW_START, 0xff, ROM_WINDOW_SIZE);
	memset(memory + 0x000a0000, 0x00, 0x00020000);
	memset(memory + 0x000ce000, 0x00, 0x00002000);
	if (load_file(boot1, memory + BOOT1_OFFSET, 32768, 0, &boot1_size)) {
		perror(boot1);
		goto out;
	}
	if (load_file(boot0, memory + BOOT0_128_OFFSET, 65536, 131072,
		      &boot0_size)) {
		perror(boot0);
		goto out;
	}
	if (boot0_size == 65536) {
		memmove(memory + BOOT0_64_OFFSET, memory + BOOT0_128_OFFSET,
			boot0_size);
		memset(memory + BOOT0_128_OFFSET, 0xff, boot0_size);
	}
	if (disk) {
		ide = z86_ide_open_cow(disk, ide_debug, disk_readonly);
		if (!ide) {
			perror(disk);
			goto out;
		}
		printf("IDE0: %s (%s%" PRIu64 " MiB%s)\n", disk,
		       z86_ide_is_dynamic_vhd(ide) ? "dynamic VHD, " : "",
		       ((uint64_t)z86_ide_total_sectors(ide)) >> 11,
		       z86_ide_cow_readonly(ide) ? ", read-only, writes in RAM" :
		       z86_ide_readonly(ide) ? ", read-only" : "");
	}
	input = z86_input_open(keyboard, mouse, input_debug);
	if (!input) {
		perror("open evdev input");
		goto out;
	}
	if (keyboard)
		printf("keyboard: %s\n", keyboard);
	if (mouse)
		printf("mouse: %s\n", mouse);
	__sync_synchronize();
	dma_base = ((uint64_t)(reg_read(regs, REG_BASE_HI) & 0xff) << 32) |
		   reg_read(regs, REG_BASE_LO);
	printf("staged %zu-byte VGA and %zu-byte system ROM in %zu MiB at %#"
	       PRIx64 "\n", boot1_size, boot0_size,
	       memory_size / (1024 * 1024), dma_base);
	printf("CMA: guest %#x+%#x, packed VGA %#x+%#x\n",
	       Z86_GUEST_OFFSET, Z86_GUEST_SIZE,
	       Z86_PACKED_VGA_OFFSET, Z86_PACKED_VGA_SIZE);
	signal(SIGINT, signal_stop);
	signal(SIGTERM, signal_stop);
	signal(SIGHUP, signal_stop);
	if (!headless && !no_wait) {
		drm_pid = start_drm();
		if (drm_pid < 0)
			goto out;
	}
	reg_write(regs, REG_CONTROL, 1);
	reg_write(regs, REG_VIDEO_CONTROL, 1U);
	running = true;
	printf("z86 released from reset; %s MiB RAM; audio %sx; %s\n",
	       ram_mb, audio_boost,
	       headless ? "headless" : "1080p DisplayPort scanout");
	printf("Press Ctrl+Alt+Esc to stop z86 and return to the Linux console.\n");
	if (ide) {
		if (z86_ide_start(ide, &mgmt_bus)) {
			perror("initialize IDE0 management service");
			goto out;
		}
		printf("IDE0 management service ready\n");
	}
	if (no_wait) {
		result = 0;
		goto out;
	}

	while (!stopping) {
		uint32_t media_requests = reg_read(regs, REG_MGMT_STATUS);
		uint8_t ide_request = media_requests & 7;
		uint8_t ide1_request = (media_requests >> 3) & 7;
		uint64_t now_ms;

		if (drm_pid > 0) {
			int st = 0;
			pid_t w = waitpid(drm_pid, &st, WNOHANG);
			if (w == drm_pid) {
				drm_pid = -1;
				if (WIFSIGNALED(st))
					fprintf(stderr, "z86-drm killed by signal %d; stopping z86\n",
						WTERMSIG(st));
				else if (WIFEXITED(st) && WEXITSTATUS(st) != 0)
					fprintf(stderr, "z86-drm exited with status %d; stopping z86\n",
						WEXITSTATUS(st));
				else
					printf("z86-drm exited; stopping z86\n");
				break;
			}
		}
		if (ide && (ide_request || ide1_request) &&
		    z86_ide_service(ide, &mgmt_bus, ide_request,
				 ide1_request)) {
			perror("IDE0 service");
			goto out;
		}
		if (z86_input_service(input, &ps2_bus)) {
			perror("PS/2 input service");
			goto out;
		}
		if (z86_input_stop_requested(input)) {
			printf("Host quit chord pressed; stopping z86\n");
			break;
		}
		next_status = reg_read(regs, REG_BOOT_STATUS);
		now_ms = monotonic_milliseconds();
		if ((next_status & ~7U) != (status & ~7U) ||
		    now_ms >= next_status_ms) {
			show_status(regs, next_status);
			status = next_status;
			next_status_ms = now_ms + 1000;
		}
		if (!ide || (!ide_request && !ide1_request))
			usleep(50);
	}
	if (stop_and_drain(regs))
		goto out;
	running = false;
	printf("z86 stopped\n");
	if (ide)
		printf("IDE0 sectors: read=%" PRIu64 " written=%" PRIu64 "\n",
		       z86_ide_read_sectors(ide),
		       z86_ide_written_sectors(ide));
	result = 0;

out:
	if (running) {
		if (stop_and_drain(regs))
			result = 1;
	}
	stop_drm(&drm_pid);
	z86_input_close(input);
	z86_ide_close(ide);
	if (memory != MAP_FAILED)
		munmap(memory, memory_size);
	if (regs != MAP_FAILED)
		munmap((void *)regs, (size_t)page_size);
	if (fd >= 0)
		close(fd);
	if (loaded_fpga && !no_wait) {
		if (z86_fpga_unload(overlay_dir) != 0)
			fprintf(stderr, "Warning: could not restore the Linux display\n");
	}
	if (lock_fd >= 0)
		close(lock_fd);
	return result;
}
