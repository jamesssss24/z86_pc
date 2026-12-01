#!/usr/bin/env bash
# Flash the universal z86 KV260/ZCU104 sdcard.img to a microSD card and
# optionally inject a local SSH public key into partition 2 (/root/.ssh/authorized_keys),
# keeping the release sdcard.img itself completely key-free.
#
# Usage:
#   sudo ./reflash.sh /dev/sdX [sdcard.img] [--ssh-key path.pub | --no-ssh-key] [--copy file.vhd ...] [--yes]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_IMG="$(cd "$SCRIPT_DIR/../.." && pwd)/.build/linux/output-z86/images/sdcard.img"

DEV=""
IMG=""
SSH_KEY=""
NO_SSH_KEY=0
ASSUME_YES=0
COPY_FILES=()

usage() {
    sed -n '2,7p' "$0"
    exit "${1:-0}"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --ssh-key)    SSH_KEY="$2"; shift 2 ;;
        --no-ssh-key) NO_SSH_KEY=1; shift ;;
        --copy)       COPY_FILES+=("$2"); shift 2 ;;
        -y|--yes)     ASSUME_YES=1; shift ;;
        -h|--help)    usage 0 ;;
        -*)           echo "Unknown option: $1" >&2; usage 2 ;;
        *)
            if [[ -z "$DEV" ]]; then
                DEV="$1"
            elif [[ -z "$IMG" ]]; then
                IMG="$1"
            else
                echo "Unexpected argument: $1" >&2
                usage 2
            fi
            shift
            ;;
    esac
done

[[ -n "$DEV" ]] || usage 2
[[ -n "$IMG" ]] || IMG="$DEFAULT_IMG"
[[ $EUID == 0 ]] || { echo "Run with sudo: sudo $0 $*" >&2; exit 1; }
[[ -b "$DEV" ]] || { echo "Not a block device: $DEV" >&2; exit 1; }
[[ -f "$IMG" ]] || { echo "Image not found: $IMG" >&2; exit 1; }

# Safety check: refuse to overwrite the device backing / or /home.
ROOT_SRC=$(findmnt -nro SOURCE / 2>/dev/null || true)
ROOT_PK=$(lsblk -no PKNAME "$ROOT_SRC" 2>/dev/null | head -n1 || true)
DEV_BASE=$(basename "$(readlink -f "$DEV")")
if [[ -n "$ROOT_PK" && "$DEV_BASE" == "$ROOT_PK" ]]; then
    echo "Refusing to flash the system root disk ($DEV)!" >&2
    exit 1
fi

# Auto-detect the invoking user's SSH public key unless --no-ssh-key was given.
if [[ $NO_SSH_KEY -eq 0 && -z "$SSH_KEY" ]]; then
    USER_HOME=""
    if [[ -n "${SUDO_USER:-}" ]]; then
        USER_HOME=$(getent passwd "$SUDO_USER" | cut -d: -f6 || true)
    else
        USER_HOME="$HOME"
    fi
    for cand in "$USER_HOME/.ssh/id_ed25519.pub" "$USER_HOME/.ssh/id_rsa.pub"; do
        if [[ -n "$USER_HOME" && -f "$cand" ]]; then
            SSH_KEY="$cand"
            break
        fi
    done
fi

if [[ -n "$SSH_KEY" && ! -f "$SSH_KEY" ]]; then
    echo "SSH public key not found: $SSH_KEY" >&2
    exit 1
fi

echo "Target device:"
lsblk -o NAME,SIZE,MODEL,TRAN,MOUNTPOINT "$DEV"
echo ""
echo "Image:   $IMG ($(du -h "$IMG" | cut -f1))"
if [[ $NO_SSH_KEY -eq 1 || -z "$SSH_KEY" ]]; then
    echo "SSH key: (none)"
else
    echo "SSH key: $SSH_KEY"
fi
if [[ ${#COPY_FILES[@]} -gt 0 ]]; then
    echo "Copy to /root/games/: ${COPY_FILES[*]}"
fi

if [[ $ASSUME_YES -eq 0 ]]; then
    read -r -p "ALL DATA on $DEV will be overwritten. Continue? [y/N] " ans
    [[ "$ans" =~ ^[Yy]$ ]] || { echo "Aborted."; exit 1; }
fi

unmount_device_partitions() {
    local dev="$1" part target
    for part in $(lsblk -nr -o PATH "$dev" 2>/dev/null); do
        while read -r target; do
            [[ -n "$target" ]] || continue
            echo "Unmounting $part ($target) ..."
            umount "$target"
        done < <(findmnt -rn -o TARGET "$part" 2>/dev/null || true)
    done
}

# Unmount any partitions auto-mounted by Ubuntu (e.g. /dev/sdc1, /dev/sdc2).
unmount_device_partitions "$DEV"

echo "Flashing $IMG -> $DEV ..."
dd if="$IMG" of="$DEV" bs=4M status=progress conv=fsync
sync

# Re-read partition table and locate partition 2 (ext4 rootfs).
partprobe "$DEV" 2>/dev/null || blockdev --rereadpt "$DEV" 2>/dev/null || true
udevadm settle 2>/dev/null || sleep 1

if [[ "$DEV" =~ (mmcblk|nvme|loop)[0-9]+$ ]]; then
    PART2="${DEV}p2"
else
    PART2="${DEV}2"
fi

for _ in 1 2 3 4 5; do
    [[ -b "$PART2" ]] && break
    sleep 0.5
done
[[ -b "$PART2" ]] || { echo "Partition 2 ($PART2) did not appear after flashing." >&2; exit 1; }

# Give Ubuntu/udisks2 a moment if it auto-mounted the newly flashed partitions, then unmount them.
sleep 0.5
unmount_device_partitions "$DEV"

if [[ ($NO_SSH_KEY -eq 0 && -n "$SSH_KEY") || ${#COPY_FILES[@]} -gt 0 ]]; then
    MNT=$(mktemp -d)
    cleanup() {
        sync || true
        umount "$MNT" 2>/dev/null || true
        rmdir "$MNT" 2>/dev/null || true
    }
    trap cleanup EXIT

    mount "$PART2" "$MNT"

    if [[ $NO_SSH_KEY -eq 0 && -n "$SSH_KEY" ]]; then
        install -d -m 0700 -o 0 -g 0 "$MNT/root/.ssh"
        install -m 0600 -o 0 -g 0 "$SSH_KEY" "$MNT/root/.ssh/authorized_keys"
        echo "Injected SSH public key into $PART2:/root/.ssh/authorized_keys"
    fi

    if [[ ${#COPY_FILES[@]} -gt 0 ]]; then
        install -d -m 0755 -o 0 -g 0 "$MNT/root/games"
        for f in "${COPY_FILES[@]}"; do
            echo "Copying $(basename "$f") -> $PART2:/root/games/ ..."
            install -m 0644 -o 0 -g 0 "$f" "$MNT/root/games/$(basename "$f")"
        done
    fi

    sync
    umount "$MNT"
    rmdir "$MNT"
    trap - EXIT
fi

unmount_device_partitions "$DEV"
sync
echo "Done! Safe to eject $DEV and insert into KV260 or ZCU104."
