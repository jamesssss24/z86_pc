# z86_pc bitstream for the ZCU104; see README.md.
VIVADO ?= $(HOME)/Xilinx/Vivado/2024.2/bin/vivado
BOOTGEN ?= $(HOME)/Xilinx/Vivado/2024.2/bin/bootgen
PYTHON ?= python3
RUN ?= app
SYNTH_STRATEGY ?= Vivado Synthesis Defaults
IMPL_STRATEGY ?= Vivado Implementation Defaults
CLOCK ?= 100
STOP ?=
DEFINES ?=
PC := $(abspath ../..)
Z86_DIR ?= $(if $(wildcard ../../z86/rtl/files.f),$(abspath ../../z86),$(if $(wildcard ../../../04.z86/rtl/files.f),$(abspath ../../../04.z86),$(abspath ../../../z86)))
CPU := $(abspath $(Z86_DIR))
KV260 := $(abspath ../kv260)
OUT := $(PC)/.build/zcu104/$(RUN)
PLAT_BUILD := $(OUT)/platform/build
IMPL := $(PLAT_BUILD)/vivado/z86_pc.runs/impl_1

.PHONY: bitstream bitstream_fast bitstream_release xsa package
SHELL := /bin/bash
.SHELLFLAGS := -o pipefail -c

bitstream:
	$(MAKE) -C $(CPU) microcode-rtl
	$(PYTHON) $(KV260)/scripts/prepare.py --out $(OUT) --board zcu104 --z86-dir $(CPU) \
		--synth-strategy "$(SYNTH_STRATEGY)" --impl-strategy "$(IMPL_STRATEGY)" --clock $(CLOCK) \
		$(foreach d,$(DEFINES),--define $(d))
	cd $(OUT) && $(VIVADO) -mode batch -nojournal -log vivado.log \
		-source platform/scripts/build.tcl $(if $(STOP),-tclargs $(STOP))

# Fast 79 MHz (~78.95 MHz) development build under Flow_RuntimeOptimized.
bitstream_fast:
	$(MAKE) bitstream CLOCK=79 IMPL_STRATEGY="Flow_RuntimeOptimized"

# 100 MHz release build using Congestion_SpreadLogic_high.
bitstream_release:
	$(MAKE) bitstream CLOCK=100 IMPL_STRATEGY="Congestion_SpreadLogic_high"

xsa:
	cd $(OUT) && $(VIVADO) -mode batch -nojournal -log xsa.log \
		-source $(KV260)/scripts/write_xsa.tcl \
		-tclargs $(PLAT_BUILD)/vivado/z86_pc.xpr $(OUT)/package/z86_pc.xsa

package:
	mkdir -p $(OUT)/package/z86-pc
	$(PYTHON) $(KV260)/scripts/check_timing.py $(PLAT_BUILD)/timing_summary.rpt \
		$(if $(ALLOW_TIMING_FAIL),--allow-fail) | tee $(OUT)/package/TIMING.txt
	printf 'all:\n{\n  z86_platform_wrapper.bit\n}\n' > $(IMPL)/z86_platform_wrapper.bif
	cd $(IMPL) && $(BOOTGEN) -arch zynqmp -image z86_platform_wrapper.bif -w -process_bitstream bin
	cp $(IMPL)/z86_platform_wrapper.bit.bin $(OUT)/package/z86-pc/z86_pc.bit.bin
	dtc -@ -q -I dts -O dtb -o $(OUT)/package/z86-pc/z86_pc.dtbo $(OUT)/platform/overlay/z86_pc.dtso
	for f in $(OUT)/package/pl0-*.dtso; do dtc -@ -q -I dts -O dtb -o $${f%.dtso}.dtbo $$f; done
	cp $(PC)/firmware/boot0.rom $(PC)/firmware/boot1.rom $(OUT)/package/
	cd $(OUT)/package && sha256sum z86-pc/* pl0-*.dtbo boot0.rom boot1.rom TIMING.txt > SHA256SUMS
