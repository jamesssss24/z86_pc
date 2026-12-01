#!/bin/sh
# Universal z86 Buildroot post-build script for Kria KV260 and ZCU104.
# Produces a single SD image that auto-detects the board in U-Boot (boot.scr)
# and at Linux boot (S02z86-board, /sbin/z86-serial-getty, S05resize-root).
#
# Optional host-local inputs (never committed; omitted for public release images):
#   Z86_AUTHORIZED_KEYS    optional ssh public key file for root (empty for release)
#   Z86_DROPBEAR_HOST_KEY  optional Dropbear-format Ed25519 host key
#   Z86_KV260_APP_DIR      packaged KV260 app (z86-pc/, pl0-*.dtbo, boot0/1.rom)
#   Z86_ZCU104_APP_DIR     packaged ZCU104 app (z86-pc/, pl0-*.dtbo, boot0/1.rom)
#   Z86_STATIC_IP          optional static IPv4 "ip/netmask/gw" for eth0 (default: DHCP)
set -e

EXT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$BINARIES_DIR"

# Compile universal U-Boot script (ship both boot.scr and boot.scr.uimg so both
# ZCU104 U-Boot and Kria QSPI U-Boot find it immediately).
"$HOST_DIR/bin/mkimage" -A arm64 -T script -C none -n "z86 universal boot" \
	-d "$EXT_DIR/kernel/boot.cmd" "$BINARIES_DIR/boot.scr"
cp -f "$BINARIES_DIR/boot.scr" "$BINARIES_DIR/boot.scr.uimg"

# KV260's stock DTB pins /reserved-memory/linux,cma to 128 MiB, which overrides
# cma=800M on older kernels and is smaller than z86_uio's 256 MiB CMA pool.
# Raise it to 768 MiB (0x30000000, 128 MiB aligned) when present.
for dtb in "$BINARIES_DIR"/*.dtb; do
	[ -f "$dtb" ] || continue
	if "$HOST_DIR/bin/fdtget" "$dtb" /reserved-memory/linux,cma size >/dev/null 2>&1; then
		"$HOST_DIR/bin/fdtput" -t x "$dtb" /reserved-memory/linux,cma size 0 30000000
	fi
done

# Configure boot-time read-only rootfs fsck, dynamic serial getty (ttyPS1 on
# KV260, ttyPS0 on ZCU104), and DisplayPort tty1 getty.
if [ -f "$TARGET_DIR/etc/inittab" ]; then
	if ! grep -q '/sbin/z86-fsck-root' "$TARGET_DIR/etc/inittab"; then
		sed -i '\|::sysinit:/bin/mount -o remount,rw /|i ::sysinit:/sbin/z86-fsck-root' "$TARGET_DIR/etc/inittab"
	fi
	sed -i '/# GENERIC_SERIAL/d' "$TARGET_DIR/etc/inittab"
	if ! grep -q '/sbin/z86-serial-getty' "$TARGET_DIR/etc/inittab"; then
		echo '::respawn:/sbin/z86-serial-getty' >> "$TARGET_DIR/etc/inittab"
	fi
	if ! grep -q '^tty1::' "$TARGET_DIR/etc/inittab"; then
		echo 'tty1::respawn:/sbin/getty 38400 tty1' >> "$TARGET_DIR/etc/inittab"
	fi
fi

# Optional static IPv4 override; default overlay/etc/network/interfaces uses DHCP
# so KV260 and ZCU104 can each receive deterministic per-MAC leases.
if [ -n "$Z86_STATIC_IP" ]; then
	OLD_IFS="$IFS"
	IFS=/
	set -- $Z86_STATIC_IP
	IFS="$OLD_IFS"
	cat > "$TARGET_DIR/etc/network/interfaces" <<-__EOF
		auto lo
		iface lo inet loopback

		auto eth0
		iface eth0 inet static
		  address $1
		  netmask ${2:-255.255.255.0}
		  gateway ${3:-192.168.0.1}
		__EOF
fi

if [ -n "$Z86_AUTHORIZED_KEYS" ] && [ -f "$Z86_AUTHORIZED_KEYS" ]; then
	install -d -m 0700 "$TARGET_DIR/root/.ssh"
	install -m 0600 "$Z86_AUTHORIZED_KEYS" "$TARGET_DIR/root/.ssh/authorized_keys"
fi

if [ -n "$Z86_DROPBEAR_HOST_KEY" ]; then
	if [ ! -s "$Z86_DROPBEAR_HOST_KEY" ]; then
		echo "post-build: specified Dropbear host key is missing or empty" >&2
		exit 1
	fi
	if [ -L "$TARGET_DIR/etc/dropbear" ]; then
		unlink "$TARGET_DIR/etc/dropbear"
	fi
	install -d -m 0700 "$TARGET_DIR/etc/dropbear"
	install -m 0600 "$Z86_DROPBEAR_HOST_KEY" "$TARGET_DIR/etc/dropbear/dropbear_ed25519_host_key"
fi

# Install per-board bitstreams (/lib/firmware/z86-pc/{kv260,zcu104}/) plus shared
# PL0 clock sweep overlays (/usr/share/z86-pc/) and BIOS/VGA ROMs (/root/z86-pc/).
install_app() {
	local board="$1" app_dir="$2"
	[ -n "$app_dir" ] || return 0
	install -d "$TARGET_DIR/lib/firmware/z86-pc/$board" \
	           "$TARGET_DIR/usr/share/z86-pc" \
	           "$TARGET_DIR/root/z86-pc"
	install -m 0644 "$app_dir/z86-pc/z86_pc.bit.bin" \
	                "$app_dir/z86-pc/z86_pc.dtbo" \
	                "$TARGET_DIR/lib/firmware/z86-pc/$board/"
	for dtbo in "$app_dir"/pl0-*.dtbo; do
		[ -f "$dtbo" ] || continue
		install -m 0644 "$dtbo" "$TARGET_DIR/usr/share/z86-pc/"
	done
	if [ -f "$app_dir/boot0.rom" ] && [ -f "$app_dir/boot1.rom" ]; then
		install -m 0644 "$app_dir/boot0.rom" "$app_dir/boot1.rom" \
		                "$TARGET_DIR/root/z86-pc/"
	fi
}

install_app kv260  "$Z86_KV260_APP_DIR"
install_app zcu104 "$Z86_ZCU104_APP_DIR"
