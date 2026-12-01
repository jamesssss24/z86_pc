#!/bin/sh
# Universal z86 post-image script: assemble boot.vfat + rootfs.ext4 into one
# sdcard.img that boots on both Kria KV260 and ZCU104.
set -e

BOARD_DIR="$(dirname "$0")"
exec support/scripts/genimage.sh -c "${BOARD_DIR}/genimage.cfg"
