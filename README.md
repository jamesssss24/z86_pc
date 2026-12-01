# z86_pc - Full PC Platform & FPGA SoC for `z86`

A complete Pentium Pro–class PC-compatible SoC, FPGA platform, and Verilator simulator (headless, interactive SDL2, and lockstep `--cosim`) built around the [`z86`](https://github.com/nand2mario/z86) superscalar out-of-order IA-32 CPU. Targets Xilinx UltraScale+ boards — including the **ZCU104** (`XCZU7EV`) and the $250 **Kria KV260** (`XCK26`) — from a single universal SD card image.

Supports **MS-DOS 6.22 / FreeDOS**, **Windows 3.11 + `EMM386`**, **Windows 95 OSR2**, **Windows 98 SE**, **Windows NT 4.0 Workstation**, and **32-bit `i686` Linux 6.18** over 1080p DisplayPort direct scanout with Sound Blaster 16 / OPL3 audio, IDE HDD, PS/2 keyboard & mouse, dynamic runtime PL0 clock switching (`75`–`150 MHz`), and an integrated `BUFGCE` hardware debugger (`z86-dbg`).

---

## Live FPGA Hardware Showcase

| SpeedSys 4.78 (`150 MHz` ZCU104) | Quake (`150 MHz` ZCU104, `35.2 FPS`) |
| :---: | :---: |
| ![SpeedSys 150 MHz](docs/images/speedsys_150mhz.png) | ![Quake 150 MHz](docs/images/quake_150mhz.png) |

| Windows 95 OSR2 (`1024×768` SVGA) | Windows NT 4.0 Workstation (Live ZCU104) |
| :---: | :---: |
| ![Windows 95 Desktop](docs/images/win95_desktop.png) | ![Windows NT 4.0 Logon](docs/images/win_nt4_logon.png) |

| 32-Bit `i686` Linux 6.18 + CoreMark-PRO (Live ZCU104) |
| :---: |
| ![i686 Linux CoreMark-PRO](docs/images/linux_coremark_pro.png) |

---

## Quick Start (Verilator + SDL2 Simulator)

Requires Python 3.10+, NASM, Verilator 5.x, SDL2, and a C++17 compiler:

```sh
# Clone with the z86 CPU submodule:
git clone --recursive https://github.com/nand2mario/z86_pc.git
cd z86_pc

# Boot any x86 disk image interactively in an SDL2 window (real VGA scanout + PS/2 keyboard):
make sim DISK=/path/to/disk.img

# Headless self-checking verification suites (paged-OS integration + BUFGCE debugger + Linux tools):
make test
make hw-debug-test
make -C linux check
```

`Z86_DIR` defaults to the `./z86` submodule (override with `Z86_DIR=/path/to/z86` if developing against a separate CPU checkout).

### Interactive SDL2 Defaults
- Fast SDRAM model, `15,360 KiB` extended RAM (`16 MiB` total; override with `--extended-kb`), and unbounded runtime.
- Guest disk writes remain in memory so the source disk image is never modified.
- `run.py` automatically injects `SWITCHES=/F` into a disposable copy of FAT16 DOS images to skip the 2-second MS-DOS startup delay (`--as-is` boots unmodified).

---

## FPGA Platforms (ZCU104 & Kria KV260)

Both boards share the unified platform RTL (`boards/kv260/rtl/`) and build scripts, differing only in CPU profile and board constraints:

| Board | FPGA | CPU Profile | Routed Area & Worst-Case Fmax (`v0.1`) | Build Command | Documentation |
| --- | --- | --- | --- | --- | --- |
| **ZCU104** | `XCZU7EV` | `Z86_PROFILE_FULL` (3-wide OOO, `16K/16K/512K`) | `183.6k` LUTs (`79.7%`), **`108.1 MHz`** | `make -C boards/zcu104 bitstream package` | [`boards/zcu104/README.md`](boards/zcu104/README.md) |
| **Kria KV260** | `XCK26` | `Z86_PROFILE_LITE` (1-dec/2-issue OOO, `8K/8K/256K`) | `94.5k` LUTs (`80.7%`), **`111.8 MHz`** | `make -C boards/kv260 bitstream package` | [`boards/kv260/README.md`](boards/kv260/README.md) |

### Universal Host Linux SD Card & `z86-run` (`linux/`)

Prebuilt universal microSD images (`z86-pc-v0.1-sdcard.img.xz`, `42 MiB` compressed / `321 MiB` raw, containing the routed `v0.1` bitstreams for both ZCU104 and Kria KV260, SHA-256 `ef2ca0f37d544733f0b28ac7a3ace38a6193f8bcacdd0ba625d77a27a37bfe31`) are published on the [GitHub Releases](https://github.com/nand2mario/z86_pc/releases) page:

```sh
xzcat z86-pc-v0.1-sdcard.img.xz | sudo dd of=/dev/sdX bs=4M status=progress conv=fsync
```

To build from source, a single Buildroot `2026.02.3` external tree (`BR2_EXTERNAL_Z86_PATH`, see [`linux/README.md`](linux/README.md)) builds one universal `~321 MiB` `sdcard.img` that boots **both ZCU104 and Kria KV260** from the same card (`S02z86-board` auto-selects board DTB/bitstream/hostname; `S05resize-root` expands rootfs online on first boot).

All guest launch, clock switching, FPGA management, IDE serving, DisplayPort scanout, and USB input are driven by a single C binary **`z86-run`**:

```sh
# Boot a disk image at 100 MHz with 64 MiB guest RAM (auto-detects USB keyboard & mouse):
z86-run --disk /root/win98.vhd --ram-mb 64 --clock 100

# Live silicon frequency sweep (75–150 MHz via bundled pl0-*.dtbo + dynamic REG_CLOCK_HZ):
z86-run --disk /root/dos.img --ram-mb 16 --clock 150
z86-run --list-clocks
z86-run --status
```

- **Dynamic PL0 Clock & PIT/RTC/Audio Scaling:** `z86_control` exposes `REG_CLOCK_HZ` (`0xC8`), programmed automatically by `z86-run` from `/sys/kernel/debug/clk/pl0_ref/clk_rate` before releasing CPU reset so the `1.193182 MHz` PIT, RTC, and SB16/OPL3 audio stay exact across all 10 packaged `pl0-*.dtbo` frequencies (`75`, `79`, `83`, `100`, `115`, `120`, `125`, `133`, `136`, `150 MHz`).
- Press **`Ctrl+Alt+Esc`** at any time to cleanly stop the guest and return to the Linux console.

### `BUFGCE` Hardware Debugger (`z86-dbg`)

`z86_platform_core` includes a lightweight (`~470 LUTs`, `1 BRAM36`) always-on hardware debugger (`z86_hw_debug.sv` + `z86_cpu_clock_gate.v`, ABI `1.11`, disableable with `-DZ86_DISABLE_HW_DEBUG`). It freezes `clk_cpu` cleanly through a synchronous `BUFGCE` only after all in-flight AXI4 DRAM reads/writes and IDE/mgmt transfers drain, while keeping `z86_control` on always-running `aclk`:

```sh
z86-dbg status                       # live state, CS:EIP, CPL/PE/PG/HLT, IPC, bus/L2 status
z86-dbg halt                         # AXI4-safe clock-gated freeze
z86-dbg regs                         # architectural GPRs, EIP, EFLAGS, segments, CR0/CR2/CR3/CR4
z86-dbg pipe                         # ROB, RS, MS, IFU/ILD, MOB, PMH, L1/L2 deadlock diagnostics
z86-dbg trace 32                     # 512-entry BRAM retired-PC / uIP / event ring buffer
z86-dbg step 5                       # exact 5-cycle clock step
z86-dbg stepi                        # step 1 retired macro-instruction (with cycle safety bound)
z86-dbg bp 0 0008:fe546654           # hardware CS:EIP breakpoint (retire or fetch)
z86-dbg watchdog 50000000 ign_hlt    # auto-freeze on pipeline deadlock (ignoring HLT idle)
z86-dbg vmem auto 0xc000a800 64      # 32-bit IA-32 page-table walk + guest RAM hex dump
z86-dbg resume                       # resume live execution
```

---

## Firmware & Provenance (`firmware/`)

- [`firmware/boot0.rom`](firmware/README.md): Open-source **Bochs BIOS r13073** (`LGPL-2.1-or-later`) with the `1996` Y2K date fix (unmodified `SPEEDSYS.EXE`) and a 35-byte `INT 1Ah AX=B101h` PCI BIOS installation-check stub at `0xC800` (enabling Windows NT 4.0 `ATAPI.SYS` without switching away from Bochs BIOS).
- [`firmware/boot1.rom`](firmware/README.md): Tseng Laboratories **ET4000 V8.00N** legacy VGA BIOS (required for ET4000 SVGA modes; replaceable at runtime with LGPL Plex86/Bochs VGABIOS for purely open-source standard VGA).
- See [`LICENSE`](LICENSE), [`NOTICE`](NOTICE), and [`firmware/manifest.json`](firmware/manifest.json) for full provenance and SHA-256 hashes.

---

## Verification, Co-Simulation & Snapshots

### Self-Checking Verification (`make test`, `make hw-debug-test`, `make -C linux check`)

| Test Suite | Coverage |
| --- | --- |
| `tests/test_paged_os.py` (`paged_os.asm`) | End-to-end 32-bit protected mode, paging, Ring-3, `#PF` demand paging, IDE PIO, IRQ, and planar VGA ordering (`fast` & `timed` memory) |
| `tests/tb_hw_debug.sv` | All 10 `BUFGCE` hardware debugger scenarios (AXI4 drain-then-gate, breakpoints, step/stepi, watchdog, trace ring, register mux) |
| `linux/userspace/test_z86_{platform,dbg}.c` | Host unit tests for `z86-run` and `z86-dbg` |

### Lockstep `--cosim` & Portable Snapshots
For deep OS/game divergence triage, `make cosim` fetches the pinned 86Box CPU core and builds a lockstep Verilator binary comparing `z86` retirement-by-retirement against 86Box (`sim/cosim/`, `sim/cosim_host.cpp`, `sim/cosim_patch.py`), with portable architectural snapshots (`--snapshot-dir` / `--snapshot-at` / `--restore-snapshot`) that survive RTL rebuilds across real, protected, and paged modes (including full x87 and `CR4` state).

---

## Credits

- **PC Chipset Peripherals:** Derived from [ao486_MiSTer](https://github.com/MiSTer-devel/ao486_MiSTer) (originally by Aleksander Osman, extended by the MiSTer FPGA community).
- **OPL3 FM Synthesizer:** [opl3_fpga](https://github.com/gtaylormb/opl3_fpga) by Greg Taylor.
- **Co-Simulation, Firmware & Tooling:** [86Box](https://github.com/86Box/86Box) (`--cosim` x86 CPU reference), [Bochs](https://bochs.sourceforge.io/) (open-source system BIOS `boot0.rom`), [Verilator](https://www.veripool.org/verilator/), [NASM](https://www.nasm.us/), and SDL2.

See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for full license terms and third-party attribution.
