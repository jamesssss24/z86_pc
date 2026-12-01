# z86 Linux: single universal Buildroot distribution for BOTH KV260 and ZCU104.
#
#   make check                   verify native userspace (z86-run, z86-drm) & unit tests
#   make psu-init XSA=file.xsa   import ZCU104 PS initialization from Vivado XSA
#   make image                   build one universal sdcard.img for KV260 and ZCU104
#   make fetch                   download missing sources in parallel
#   make config | source | menuconfig
#
# Buildroot works out of tree in Z86_WORK (default: .build/linux).
# Optional host-local inputs (never committed; leave Z86_AUTHORIZED_KEYS empty for releases):
#   Z86_KV260_APP_DIR      packaged KV260 bitstream dir (z86-pc/, pl0-*.dtbo, boot0/1.rom)
#   Z86_ZCU104_APP_DIR     packaged ZCU104 bitstream dir (z86-pc/, pl0-*.dtbo, boot0/1.rom)
#   Z86_AUTHORIZED_KEYS    optional ssh public key for root (omitted in release images)
#   Z86_DROPBEAR_HOST_KEY  optional Dropbear-format Ed25519 host key
#   Z86_STATIC_IP          optional static IPv4 "ip/netmask/gateway" (default: DHCP)

PYTHON ?= python3

Z86_WORK ?= $(abspath ../.build/linux)
Z86_DL ?= $(Z86_WORK)/dl
Z86_DROPBEAR_HOST_KEY ?=
Z86_AUTHORIZED_KEYS ?=
Z86_KV260_APP_DIR ?=
Z86_ZCU104_APP_DIR ?=
Z86_STATIC_IP ?=

BR_VERSION := 2026.02.3
BR_SHA256  := 5a59e7501b0b4ec52c41f4bfa79412320e0b37eae5f719605a258e8d0c6fc7fb
BR_TARBALL := $(Z86_WORK)/buildroot-$(BR_VERSION).tar.xz
BR_SRC     := $(Z86_WORK)/buildroot-$(BR_VERSION)
BR_OUT     := $(Z86_WORK)/output-z86
DEFCONFIG  := z86_defconfig
BR_MAKE     = $(MAKE) -C $(BR_OUT) BR2_DL_DIR=$(Z86_DL) \
	Z86_AUTHORIZED_KEYS="$(Z86_AUTHORIZED_KEYS)" \
	Z86_DROPBEAR_HOST_KEY="$(Z86_DROPBEAR_HOST_KEY)" \
	Z86_KV260_APP_DIR="$(if $(Z86_KV260_APP_DIR),$(abspath $(Z86_KV260_APP_DIR)))" \
	Z86_ZCU104_APP_DIR="$(if $(Z86_ZCU104_APP_DIR),$(abspath $(Z86_ZCU104_APP_DIR)))" \
	Z86_STATIC_IP="$(Z86_STATIC_IP)"
PSU_INIT   := linux/board/zcu104/psu_init_gpl.c

.PHONY: check psu-init config fetch source menuconfig image

check:
	$(MAKE) -C userspace clean all test && $(MAKE) -C userspace clean

# The ZCU104 XSA (boards/zcu104, `make xsa`) carries Vivado's generated
# psu_init_gpl.c/.h for the design's PS configuration.
psu-init:
	test -n "$(XSA)"
	unzip -o -j -d linux/board/zcu104 "$(XSA)" psu_init_gpl.c psu_init_gpl.h
	sha256sum "$(XSA)" linux/board/zcu104/psu_init_gpl.c linux/board/zcu104/psu_init_gpl.h

$(BR_TARBALL):
	mkdir -p $(dir $@)
	curl -fL -o $@.tmp https://buildroot.org/downloads/$(notdir $@)
	echo "$(BR_SHA256)  $@.tmp" | sha256sum -c -
	mv $@.tmp $@
$(BR_SRC)/Makefile: $(BR_TARBALL)
	echo "$(BR_SHA256)  $<" | sha256sum -c -
	tar -C $(Z86_WORK) -xf $<
	touch $@
$(BR_OUT)/.config: $(BR_SRC)/Makefile linux/configs/$(DEFCONFIG)
	$(MAKE) -C $(BR_SRC) O=$(BR_OUT) BR2_EXTERNAL=$(abspath linux) $(DEFCONFIG)
config: $(BR_OUT)/.config
FETCH_JOBS ?= 12
fetch: $(BR_OUT)/.config
	$(BR_MAKE) -s show-info | $(PYTHON) tools/br_downloads.py $(Z86_DL) | \
		$(PYTHON) tools/br_fetch.py $(FETCH_JOBS)
source: $(BR_OUT)/.config
	$(BR_MAKE) source
menuconfig: $(BR_OUT)/.config
	$(BR_MAKE) menuconfig

image: check $(BR_OUT)/.config
	test -f $(PSU_INIT) || { echo 'Import the ZCU104 PS initialization first: make psu-init XSA=...' >&2; exit 1; }
	$(BR_MAKE)
	cd $(BR_OUT)/images && sha256sum sdcard.img boot.bin u-boot.itb boot.scr Image \
		zynqmp-zcu104-revC.dtb zynqmp-smk-k26-revA-sck-kv-g-revB.dtb rootfs.ext4
