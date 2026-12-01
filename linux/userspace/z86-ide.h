// SPDX-License-Identifier: MIT
#ifndef Z86_IDE_H
#define Z86_IDE_H

#include <stdbool.h>
#include <stdint.h>

struct z86_mgmt_bus {
	void *context;
	int (*read)(void *context, uint16_t address, uint16_t *value);
	int (*write)(void *context, uint16_t address, uint16_t value);
};

struct z86_ide;

struct z86_ide *z86_ide_open(const char *path, bool debug);
struct z86_ide *z86_ide_open_cow(const char *path, bool debug, bool cow_readonly);
void z86_ide_close(struct z86_ide *ide);
int z86_ide_start(struct z86_ide *ide, const struct z86_mgmt_bus *bus);
int z86_ide_service(struct z86_ide *ide, const struct z86_mgmt_bus *bus,
		     uint8_t ide0_request, uint8_t ide1_request);
uint64_t z86_ide_read_sectors(const struct z86_ide *ide);
uint64_t z86_ide_written_sectors(const struct z86_ide *ide);
bool z86_ide_readonly(const struct z86_ide *ide);
bool z86_ide_cow_readonly(const struct z86_ide *ide);
bool z86_ide_is_dynamic_vhd(const struct z86_ide *ide);
uint32_t z86_ide_total_sectors(const struct z86_ide *ide);

#endif
