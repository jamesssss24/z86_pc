// SPDX-License-Identifier: MIT
#ifndef Z86_INPUT_H
#define Z86_INPUT_H

#include <stdbool.h>
#include <stdint.h>

struct z86_ps2_bus {
	void *context;
	uint32_t (*status)(void *context);
	void (*write_keyboard)(void *context, uint8_t value);
	void (*write_mouse)(void *context, uint8_t value);
	void (*clear_host)(void *context, unsigned mask);
};

struct z86_input;

struct z86_input *z86_input_open(const char *keyboard, const char *mouse,
				   int debug);
void z86_input_close(struct z86_input *input);
int z86_input_service(struct z86_input *input,
		       const struct z86_ps2_bus *bus);
bool z86_input_stop_requested(const struct z86_input *input);

#endif
