# z86 Linux Distribution (Universal `KV260` + `ZCU104` SD Image)

This directory contains a **single unified Buildroot `2026.02.3` Linux distribution**,
kernel driver (`z86_uio.ko`), and native userspace runner (`z86-run` and `z86-drm`)
that produces **one universal `sdcard.img`** booting on both ZynqMP FPGA boards:

- **ZCU104 (`xczu7ev-2`, 3-wide `Z86_PROFILE_FULL`):** boots `boot.bin` + `u-boot.itb` from SD (SW6 = ON, OFF, OFF, OFF), `boot.scr` selects `zynqmp-zcu104-revC.dtb` & `ttyPS0`, `S02z86-board` sets hostname `z86-zcu104` and activates `/lib/firmware/z86-pc/zcu104/`.
- **Kria KV260 (`xck26-2LV`, 1-wide OOO `Z86_PROFILE_LITE`):** boots from onboard QSPI U-Boot (ignoring `boot.bin`/`u-boot.itb` on SD), `boot.scr` selects `zynqmp-smk-k26-revA-sck-kv-g-revB.dtb` (or `revA`) & `ttyPS1`, `S02z86-board` sets hostname `z86-kv260` and activates `/lib/firmware/z86-pc/kv260/`.

| Part | Source |
| --- | --- |
| Universal Buildroot config | [linux/configs/z86_defconfig](linux/configs/z86_defconfig) + [boot.cmd](linux/kernel/boot.cmd) + [genimage.cfg](linux/board/common/genimage.cfg) |
| Kernel | `linux-xlnx` 6.18 (`3128e0f`), [defconfig](linux/kernel/defconfig), [0001-kv260-usb-reset.patch](linux/kernel/0001-kv260-usb-reset.patch), [0002-zynqmp-dpsub-live-audio.patch](linux/kernel/0002-zynqmp-dpsub-live-audio.patch), [linux.fragment](linux/board/common/linux.fragment), `fbcon=font:TER16x32` large console font |
| `z86_uio` driver | [kernel/z86_uio.c](kernel/z86_uio.c) (`256 MiB` CMA guest + VGA buffer) |
| `z86-run` (main binary) & `z86-drm` | [userspace/](userspace/): FPGA overlay load/unload, dynamic PL0 clock switching (`--clock`), `REG_CLOCK_HZ` PIT/RTC/audio scaling, IDE fixed/dynamic VHD service, native USB evdev keyboard/mouse auto-detection, DisplayPort scanout |
| First-boot & networking | Boot-time rootfs auto-fsck ([z86-fsck-root](linux/board/common/overlay/sbin/z86-fsck-root)), online rootfs auto-resize ([S05resize-root](linux/board/common/overlay/etc/init.d/S05resize-root)), runtime board/bitstream selector ([S02z86-board](linux/board/common/overlay/etc/init.d/S02z86-board)), dynamic serial + `tty1` getty, DHCP on `eth0` ([tools/setup_host_dhcp.sh](tools/setup_host_dhcp.sh) for direct Ethernet per-MAC leases), Dropbear SSH (no pre-installed SSH keys in release builds) |

Run `make -C linux check` to verify cross-compilation of `z86-run`, `z86-drm`, and `z86-dbg`
plus the host unit tests (`test_z86_platform` and `test_z86_dbg`).

## Build

```sh
# 1. Build & package bitstreams for both boards
make -C boards/kv260  bitstream package RUN=kv260_115  CLOCK=115 IMPL_STRATEGY="Performance_Explore" ALLOW_TIMING_FAIL=1
make -C boards/zcu104 bitstream package RUN=zcu104_115 CLOCK=115 IMPL_STRATEGY="Performance_ExplorePostRoutePhysOpt" ALLOW_TIMING_FAIL=1

# 2. Build one universal SD card image containing both board bitstreams (no SSH keys)
make -C linux image \
    Z86_KV260_APP_DIR=.build/kv260/kv260_115/package \
    Z86_ZCU104_APP_DIR=.build/zcu104/zcu104_115/package
```

Optional host-local inputs (never committed; keep `Z86_AUTHORIZED_KEYS` unset for public release images):
- `Z86_KV260_APP_DIR` / `Z86_ZCU104_APP_DIR`: packaged board bitstreams, installed to `/lib/firmware/z86-pc/{kv260,zcu104}/` plus shared `/usr/share/z86-pc/pl0-*.dtbo` and `/root/z86-pc/boot{0,1}.rom`.
- `Z86_AUTHORIZED_KEYS`: optional SSH public key file for local dev builds.
- `Z86_STATIC_IP`: optional static IPv4 `"address/netmask/gateway"` (default is DHCP).

Output: `.build/linux/output-z86/images/sdcard.img` (`~320 MiB`; auto-expands on first boot to fill the full microSD card).

## Usage (`z86-run`)

Write `sdcard.img` to a microSD card (using [`tools/reflash.sh`](tools/reflash.sh), which also optionally injects your local SSH public key into partition 2 while keeping the release `sdcard.img` key-free):

```sh
sudo linux/tools/reflash.sh /dev/sdX
# Or raw dd with no SSH key:
sudo dd if=.build/linux/output-z86/images/sdcard.img of=/dev/sdX bs=4M status=progress conv=fsync
```

Insert the SD card into **either** KV260 or ZCU104 and log in as `root` (no password) on DisplayPort `tty1` or serial console (`115200 8N1`).

```sh
z86-run                                      # print usage help
z86-run /root/dos.vhd                        # default 100 MHz, 16 MiB RAM, 1080p DP, Ctrl+Alt+Esc quits
z86-run /root/win98.vhd --clock 115 --ram-mb 128 --audio-boost 2
z86-run /root/quake.vhd --clock 125 -r       # 125 MHz sweep, read-only RAM copy-on-write
z86-run /root/dos.vhd --headless --clock 115 # serial/SSH headless run without z86-drm
z86-run --list-clocks                        # list installed pl0-*.dtbo frequencies & active pl0_ref
z86-run --status                             # show board, FPGA overlay, PL0 clock, UIO, CMA, DP driver
z86-run --rate 115                           # change PL0 clock rate immediately
z86-run --load --clock 115                   # load FPGA bitstream & clock without starting guest
z86-run --unload                             # stop guest, unload FPGA, restore 100 MHz & Linux console
z86-run --check /root/dos.vhd --clock 115    # validate disk, ROMs, overlay & input without touching hardware
```
