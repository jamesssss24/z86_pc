.DEFAULT_GOAL := build
PYTHON ?= python3
VERILATOR ?= verilator
JOBS ?= $(shell nproc 2>/dev/null || echo 16)
ROOT := $(abspath .)
Z86_DIR ?= $(if $(wildcard z86/rtl/files.f),$(abspath z86),$(if $(wildcard ../04.z86/rtl/files.f),$(abspath ../04.z86),$(abspath ../z86)))
CPU := $(abspath $(Z86_DIR))
COMMA := ,

# Shared Verilator command; each target adds its object directory and C flags.
# The executable is z86_pc; the pinned top and its classes keep the upstream name.
# Z86_SIM_ARCH_LOAD opens z86's init port to portable-snapshot restores.
# CPU_PROFILE: z86's L1 caches by default (as on hardware); the uncached
# target below selects uncached transport (Z86_UNCACHED) to compare.
CPU_PROFILE ?=
# Memory model: de10 is z86_pc_sim's SDRAM model; kv260 is the board's
# path: z86 with its L2 (Z86_L2), the PC's memory clients reaching the
# CPU's coherent port through rtl/pc_memory.sv, and an AXI DDR latency model
# behind the CPU's AXI master (rtl/kv260_memory.sv; +kv260_ddr_delay=N,
# default 24) in z86_pc_sim's Z86_WB_SIM slot. Object directories carry
# a -kv260 suffix.
MEMORY ?= de10
ifeq ($(MEMORY),kv260)
MEMORY_FLAGS := -DZ86_WB_SIM -DZ86_L2 -DZ86_SIM_L2_PROBE -Wno-PINCONNECTEMPTY \
	$(ROOT)/rtl/pc_memory.sv $(ROOT)/rtl/kv260_memory.sv
MEMORY_CFLAGS := -DZ86_KV260_MEMORY
MEMORY_SUFFIX := -kv260
else ifneq ($(MEMORY),de10)
$(error MEMORY must be de10 or kv260)
endif
FAST_SIM ?= 0
ifeq ($(FAST_SIM),1)
ASSERT_FLAGS := --no-assert -DSYNTHESIS --x-initial fast --x-assign fast
else
ASSERT_FLAGS := --assert
endif
CLOCK_RATE_HZ ?= 100000000
PLATFORM_F := $(ROOT)/.build/platform.f
VERILATE = cd $(CPU) && $(VERILATOR) --cc --exe $(ASSERT_FLAGS) --savable -o z86_pc \
	--top-module z86_pc_sim -GENABLE_X87=1 -GCLOCK_RATE_HZ=$(CLOCK_RATE_HZ) \
	$(CPU_PROFILE) -DZ86_SIM_ARCH_LOAD $(MEMORY_FLAGS) -Wno-fatal -Wno-PINMISSING -Wno-TIMESCALEMOD \
	-f rtl/files.f -f $(PLATFORM_F) $(ROOT)/rtl/observe.sv $(ROOT)/rtl/io_check.sv \
	$(ROOT)/rtl/cosim.sv $(ROOT)/rtl/perf.sv --compiler-include $(ROOT)/sim/verilator_checkpoint.h \
	$(ROOT)/sim/main.cpp $(ROOT)/sim/cosim_host.cpp $(ROOT)/sim/portable.cpp $(ROOT)/sim/snapshot.cpp $(ROOT)/sim/guest_memory.cpp \
	$(ROOT)/sim/ide_hps.cpp

# Verilate into $(1) with C flags $(2) and link flags $(3), list the model's
# state outside the CPU for portable snapshots, then compile; log to $(4).
OPT_FAST ?= -O3 -march=native
VERILATOR_THREADS ?= 0
THREAD_FLAGS := $(if $(filter-out 0,$(VERILATOR_THREADS)),--threads $(VERILATOR_THREADS),)
define BUILD_SIM
	$(VERILATE) $(THREAD_FLAGS) --output-split 15000 --output-split-cfuncs 500 --Mdir $(1) $(1)/state_table.cpp -CFLAGS '-std=c++17 $(OPT_FAST) -I$(ROOT)/sim -DZ86_THREADS=$(VERILATOR_THREADS) $(MEMORY_CFLAGS) $(2)' \
		$(if $(3),-LDFLAGS '$(3)') > $(4) 2>&1
	$(PYTHON) tools/gen_state_table.py $(1) Vz86_pc_sim $(1)/state_table.cpp >> $(4)
	MAKEFLAGS= $(MAKE) -C $(1) -f Vz86_pc_sim.mk OPT_FAST="$(OPT_FAST)" OPT_SLOW="-O0" -j $(JOBS) >> $(4) 2>&1
endef

# --cosim reference: vendored sim/cosim harness + pinned 86Box CPU core.
# Override COSIM_86BOX_DIR to use an existing local 86Box checkout; otherwise
# `make cosim` fetches the pinned 86Box commit into .build/cosim/86Box.
COSIM_DIR ?= $(ROOT)/sim/cosim
COSIM_BUILD := $(ROOT)/.build/cosim
COSIM_86BOX_URL ?= https://github.com/nand2mario/86Box.git
COSIM_86BOX_REV ?= 67498bf0a587069c1d0f386554009b9002bae9be
COSIM_86BOX_DIR ?= $(if $(wildcard $(COSIM_DIR)/86Box/src/cpu/x86seg.c),$(COSIM_DIR)/86Box,$(COSIM_BUILD)/86Box)
COSIM_GEN := $(COSIM_BUILD)/gen
COSIM_OBJ ?= $(ROOT)/.build/cosim-obj$(MEMORY_SUFFIX)
COSIM_CFLAGS := -O2 -g -w -DOPS_286_386 -DUSE_NEW_DYNAREC \
	-I$(COSIM_GEN) -I$(COSIM_DIR) -I$(COSIM_DIR)/include -I$(COSIM_86BOX_DIR)/src/cpu
COSIM_SF_DIR := $(COSIM_86BOX_DIR)/src/cpu/softfloat3e
COSIM_CXXFLAGS := -O2 -g -w -I$(COSIM_DIR) -I$(COSIM_DIR)/include \
	-I$(COSIM_86BOX_DIR)/src/cpu -I$(COSIM_SF_DIR)

.PHONY: build sdl sim cosim uncached check test checkpoint-test bios dos-test clean
build:
	$(MAKE) -C $(CPU) microcode-rtl
	mkdir -p .build
	$(PYTHON) tools/sources.py > $(PLATFORM_F)
	$(call BUILD_SIM,$(ROOT)/.build/obj$(MEMORY_SUFFIX),,,$(ROOT)/.build/build.log)

# Interactive build with an SDL window (VGA scanout) and keyboard; see README.
sdl:
	$(MAKE) -C $(CPU) microcode-rtl
	mkdir -p .build
	$(PYTHON) tools/sources.py > $(PLATFORM_F)
	$(call BUILD_SIM,$(ROOT)/.build/sdl-obj$(MEMORY_SUFFIX),-DZ86_SDL $(shell sdl2-config --cflags),$(shell sdl2-config --libs),$(ROOT)/.build/sdl-build.log)

# Turnkey interactive SDL2 PC runner: make sim DISK=path/to/disk.img [ARGS=...]
DISK ?=
sim: sdl
	Z86_PC_SIM=$(ROOT)/.build/sdl-obj$(MEMORY_SUFFIX)/z86_pc $(PYTHON) tools/run.py --as-is $(if $(DISK),--disk "$(DISK)",) $(ARGS)

# Comparison: z86 with uncached transport instead of L1 caches.
uncached: CPU_PROFILE = -DZ86_UNCACHED
uncached:
	$(MAKE) -C $(CPU) microcode-rtl
	mkdir -p .build
	$(PYTHON) tools/sources.py > $(PLATFORM_F)
	$(call BUILD_SIM,$(ROOT)/.build/uncached-obj$(MEMORY_SUFFIX),,,$(ROOT)/.build/uncached-build.log)

# Co-simulation build (--cosim), in its own object directory.
cosim:
	@if [ ! -f "$(COSIM_86BOX_DIR)/src/cpu/x86seg.c" ]; then \
		mkdir -p "$(COSIM_86BOX_DIR)"; \
		git -C "$(COSIM_86BOX_DIR)" init -q && \
		git -C "$(COSIM_86BOX_DIR)" fetch --depth 1 "$(COSIM_86BOX_URL)" "$(COSIM_86BOX_REV)" && \
		git -C "$(COSIM_86BOX_DIR)" checkout -q FETCH_HEAD; \
	fi
	$(MAKE) -C $(CPU) microcode-rtl
	mkdir -p $(COSIM_BUILD)/obj $(COSIM_BUILD)/obj/sf $(COSIM_GEN)
	$(PYTHON) sim/cosim_patch.py $(COSIM_DIR)/cosim86.c $(COSIM_BUILD)/cosim86.c \
		--cpu-dir $(COSIM_86BOX_DIR)/src/cpu --gen-dir $(COSIM_GEN)
	for f in $(COSIM_BUILD)/cosim86.c $(COSIM_DIR)/stubs.c \
	         $(COSIM_86BOX_DIR)/src/cpu/x86seg_common.c $(COSIM_GEN)/x86seg.c \
	         $(COSIM_86BOX_DIR)/src/cpu/x87.c $(COSIM_86BOX_DIR)/src/cpu/x87_timings.c; do \
		gcc $(COSIM_CFLAGS) -c -o $(COSIM_BUILD)/obj/$$(basename $$f .c).o $$f || exit 1; done
	for s in $$(sed -n '/add_library(softfloat3e/,/)/p' $(COSIM_SF_DIR)/CMakeLists.txt | \
	            tr -s ' ()' '\n' | grep -E '\.(c|cc)$$'); do \
		case $$s in \
			*.cc) g++ $(COSIM_CXXFLAGS) -c -o $(COSIM_BUILD)/obj/sf/$${s%.cc}.o $(COSIM_SF_DIR)/$$s || exit 1 ;; \
			*.c)  gcc -O2 -g -w -I$(COSIM_SF_DIR) -c -o $(COSIM_BUILD)/obj/sf/$${s%.c}.o $(COSIM_SF_DIR)/$$s || exit 1 ;; \
		esac; done
	rm -f $(COSIM_BUILD)/libcosim86.a
	gcc $(COSIM_CFLAGS) $(if $(findstring Z86_PROFILE_LITE,$(CPU_PROFILE)),-DZ86_PROFILE_LITE) -c -o $(COSIM_BUILD)/obj/z86_glue.o sim/cosim_glue.c
	ar rcs $(COSIM_BUILD)/libcosim86.a $(COSIM_BUILD)/obj/*.o $(COSIM_BUILD)/obj/sf/*.o
	{ git -C $(COSIM_86BOX_DIR) rev-parse HEAD 2>/dev/null || echo unknown; } > $(COSIM_BUILD)/source.txt
	$(PYTHON) tools/sources.py > $(PLATFORM_F)
	$(call BUILD_SIM,$(COSIM_OBJ),-DZ86_COSIM -I$(abspath $(COSIM_DIR)),-Wl$(COMMA)--wrap=cpu_has_feature -Wl$(COMMA)--wrap=is_lock_legal -Wl$(COMMA)--wrap=cpu_CPUID -Wl$(COMMA)--wrap=cpu_RDMSR -Wl$(COMMA)--wrap=cpu_WRMSR $(COSIM_BUILD)/libcosim86.a -lm,$(ROOT)/.build/cosim-build.log)

SIM_BIN := $(ROOT)/.build/obj$(MEMORY_SUFFIX)/z86_pc
PROFILE_ENV := $(if $(findstring Z86_PROFILE_LITE,$(CPU_PROFILE)),Z86_PROFILE=lite,)

test: build
	@if [ -f tests/test_pc.py ] && [ -f "$(CPU)/tests/rtl/reference.py" ]; then \
		Z86_DIR=$(CPU) Z86_PC_SIM=$(SIM_BIN) $(PROFILE_ENV) $(PYTHON) tests/test_pc.py; \
	fi
	Z86_DIR=$(CPU) Z86_PC_SIM=$(SIM_BIN) $(PROFILE_ENV) $(PYTHON) tests/test_paged_os.py

checkpoint-test: build
	@test -f tests/test_checkpoint.py || (echo 'tests/test_checkpoint.py is not included in this checkout'; exit 1)
	Z86_DIR=$(CPU) Z86_PC_SIM=$(SIM_BIN) $(PROFILE_ENV) $(PYTHON) tests/test_checkpoint.py

bios: build
	Z86_DIR=$(CPU) Z86_PC_SIM=$(SIM_BIN) $(PYTHON) tools/run.py --bios $(ARGS)

dos-test: build
	@test -f tests/test_dos.py || (echo 'tests/test_dos.py is not included in this checkout'; exit 1)
	@test -n "$(DOS_IMAGE)" || (echo 'Set DOS_IMAGE to a supplied DOS 6.22 FAT16 disk'; exit 1)
	Z86_DIR=$(CPU) Z86_PC_SIM=$(SIM_BIN) $(PYTHON) tests/test_dos.py "$(DOS_IMAGE)" $(ARGS)

.PHONY: check hw-debug-test
check:
	$(PYTHON) tools/sources.py > /dev/null

hw-debug-test:
	mkdir -p .build/hw-debug
	$(VERILATOR) --binary --timing --assert --top-module tb_hw_debug --Mdir .build/hw-debug \
		-Wno-TIMESCALEMOD \
		boards/kv260/rtl/z86_control.sv \
		boards/kv260/rtl/z86_cpu_clock_gate.v \
		boards/kv260/rtl/z86_hw_debug.sv \
		tests/tb_hw_debug.sv
	.build/hw-debug/Vtb_hw_debug

.PHONY: release-check
release-check:
	@test -f "$(CPU)/tools/release_check.py" || (echo 'release_check.py is not included in this checkout'; exit 1)
	$(PYTHON) $(CPU)/tools/release_check.py --with-pc

clean:
	rm -rf .build
