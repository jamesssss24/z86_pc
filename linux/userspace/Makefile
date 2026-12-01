ifeq ($(origin CC),default)
CC := aarch64-linux-gnu-gcc
endif
CFLAGS ?= -O2 -Wall -Wextra -Werror
INCDIR ?= ../include
CPPFLAGS += -I$(INCDIR)
LDLIBS_RUN := -lm
HOSTCC ?= cc

.PHONY: all test clean

all: z86-run z86-drm z86-dbg

z86-run: z86-run.c z86-platform.c z86-platform.h z86-ide.c z86-ide.h \
	z86-input.c z86-input.h $(INCDIR)/z86_memory_map.h $(INCDIR)/z86_regs.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ z86-run.c z86-platform.c z86-ide.c z86-input.c $(LDLIBS_RUN)

z86-drm: z86-drm.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $<

z86-dbg: z86-dbg.c z86-platform.c z86-platform.h $(INCDIR)/z86_memory_map.h $(INCDIR)/z86_regs.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ z86-dbg.c z86-platform.c $(LDLIBS_RUN)

test: test_z86_platform test_z86_dbg
	./test_z86_platform
	./test_z86_dbg

test_z86_platform: test_z86_platform.c z86-platform.c z86-platform.h
	$(HOSTCC) $(CPPFLAGS) $(CFLAGS) -o $@ test_z86_platform.c z86-platform.c $(LDLIBS_RUN)

test_z86_dbg: test_z86_dbg.c z86-dbg.c z86-platform.c z86-platform.h $(INCDIR)/z86_memory_map.h $(INCDIR)/z86_regs.h
	$(HOSTCC) $(CPPFLAGS) $(CFLAGS) -o $@ test_z86_dbg.c z86-platform.c $(LDLIBS_RUN)

clean:
	rm -f z86-run z86-drm z86-dbg test_z86_platform test_z86_dbg
