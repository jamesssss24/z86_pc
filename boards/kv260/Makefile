# z86_pc flat app for the Kria KV260; see README.md.
VIVADO ?= $(HOME)/Xilinx/Vivado/2024.2/bin/vivado
BOOTGEN ?= $(HOME)/Xilinx/Vivado/2024.2/bin/bootgen
PYTHON ?= python3
RUN ?= app
SYNTH_STRATEGY ?= Vivado Synthesis Defaults
IMPL_STRATEGY ?= Vivado Implementation Defaults
CLOCK ?= 79
STOP ?=
DEFINES ?= Z86_PROFILE_LITE
PC := $(abspath ../..)
Z86_DIR ?= $(if $(wildcard ../../z86/rtl/files.f),$(abspath ../../z86),$(if $(wildcard ../../../04.z86/rtl/files.f),$(abspath ../../../04.z86),$(abspath ../../../z86)))
CPU := $(abspath $(Z86_DIR))
OUT := $(PC)/.build/kv260/$(RUN)
PLAT_BUILD := $(OUT)/platform/build
IMPL := $(PLAT_BUILD)/vivado/z86_pc.runs/impl_1
APP := $(OUT)/package/z86-pc

.PHONY: bitstream bitstream_fast bitstream_opt package
SHELL := /bin/bash
.SHELLFLAGS := -o pipefail -c

bitstream:
	$(MAKE) -C $(CPU) microcode-rtl
	$(PYTHON) scripts/prepare.py --out $(OUT) --board kv260 --z86-dir $(CPU) \
		--synth-strategy "$(SYNTH_STRATEGY)" --impl-strategy "$(IMPL_STRATEGY)" --clock $(CLOCK) \
		$(foreach d,$(DEFINES),--define $(d))
	cd $(OUT) && $(VIVADO) -mode batch -nojournal -log vivado.log \
		-source platform/scripts/build.tcl $(if $(STOP),-tclargs $(STOP))

bitstream_fast:
	$(MAKE) bitstream CLOCK=79 IMPL_STRATEGY="Flow_RuntimeOptimized" DEFINES="$(DEFINES)"

bitstream_opt:
	$(MAKE) bitstream CLOCK=$(CLOCK) IMPL_STRATEGY="Performance_ExplorePostRoutePhysOpt" DEFINES="$(DEFINES)"

package:
	mkdir -p $(APP)
	$(PYTHON) scripts/check_timing.py $(PLAT_BUILD)/timing_summary.rpt \
		$(if $(ALLOW_TIMING_FAIL),--allow-fail) | tee $(OUT)/package/TIMING.txt
	printf 'all:\n{\n  z86_platform_wrapper.bit\n}\n' > $(IMPL)/z86_platform_wrapper.bif
	cd $(IMPL) && $(BOOTGEN) -arch zynqmp -image z86_platform_wrapper.bif -w -process_bitstream bin
	cp $(IMPL)/z86_platform_wrapper.bit.bin $(APP)/z86_pc.bit.bin
	dtc -@ -q -I dts -O dtb -o $(APP)/z86_pc.dtbo $(OUT)/platform/overlay/z86_pc.dtso
	for f in $(OUT)/package/pl0-*.dtso; do dtc -@ -q -I dts -O dtb -o $${f%.dtso}.dtbo $$f; done
	cp $(PC)/firmware/boot0.rom $(PC)/firmware/boot1.rom $(OUT)/package/
	cd $(OUT)/package && sha256sum z86-pc/* pl0-*.dtbo boot0.rom boot1.rom TIMING.txt > SHA256SUMS
