// SPDX-License-Identifier: MIT
#include "z86-platform.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void touch_file(const char *dir, const char *name)
{
	char path[512];
	int fd;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	assert(fd >= 0);
	close(fd);
}

int main(void)
{
	uint32_t hz = 0;
	bool is_mhz = false;

	assert(z86_parse_clock_spec("100", &hz, &is_mhz) == 0);
	assert(hz == 100000000U && is_mhz);
	assert(z86_parse_clock_spec("133.332MHz", &hz, &is_mhz) == 0);
	assert(hz == 133332000U && is_mhz);
	assert(z86_parse_clock_spec("115384613", &hz, &is_mhz) == 0);
	assert(hz == 115384613U && !is_mhz);
	assert(z86_parse_clock_spec("115384613Hz", &hz, &is_mhz) == 0);
	assert(hz == 115384613U && !is_mhz);
	assert(z86_parse_clock_spec("5", &hz, &is_mhz) != 0);
	assert(z86_parse_clock_spec("300", &hz, &is_mhz) != 0);
	assert(z86_parse_clock_spec("bad", &hz, &is_mhz) != 0);

	char tmpl[] = "/tmp/z86_plat_test_XXXXXX";
	char *dir = mkdtemp(tmpl);
	assert(dir != NULL);

	static const char *const files[] = {
		"pl0-74999250.dtbo",
		"pl0-78947368.dtbo",
		"pl0-99999000.dtbo",
		"pl0-115384613.dtbo",
		"pl0-124998749.dtbo",
		"pl0-133332000.dtbo",
		"pl0-149998500.dtbo",
		"unrelated.dtbo",
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		touch_file(dir, files[i]);

	uint32_t rates[16];
	size_t n = z86_scan_clock_overlays(dir, rates, 16);
	assert(n == 7);
	assert(rates[0] == 74999250U);
	assert(rates[5] == 133332000U);
	assert(rates[6] == 149998500U);

	char path[512];
	assert(z86_pick_clock_overlay(dir, "100", &hz, path, sizeof(path)) == 0);
	assert(hz == 99999000U);
	assert(z86_pick_clock_overlay(dir, "115", &hz, path, sizeof(path)) == 0);
	assert(hz == 115384613U);
	assert(z86_pick_clock_overlay(dir, "133", &hz, path, sizeof(path)) == 0);
	assert(hz == 133332000U);
	assert(z86_pick_clock_overlay(dir, "133332000", &hz, path, sizeof(path)) == 0);
	assert(hz == 133332000U);
	assert(z86_pick_clock_overlay(dir, "90", &hz, path, sizeof(path)) != 0);

	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
		unlink(path);
	}
	rmdir(dir);
	printf("PASS test_z86_platform\n");
	return 0;
}
