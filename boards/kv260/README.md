# z86 PC on the Kria KV260

This builds `z86-pc`, a flat FPGA app for the AMD **Kria KV260** (`xck26-sfvc784-2LV-c`) using the single-codebase out-of-order **`Z86_PROFILE_LITE`** profile (`z86/rtl/z86_pkg.sv`: 1-decode/2-issue OOO, `16` ROB, `8` RS, 8 KiB L1I, 8 KiB L1D, 256 KiB 2-way URAM L2, full IA-32 + 80-bit x87 FPU).

## Platform Architecture

| Component | Role |
| --- | --- |
| `z86_top` (`z86/rtl/files.f`, `DEFINES=Z86_PROFILE_LITE`) | Out-of-order `z86` IA-32 + x87 CPU with 8 KiB L1I/L1D and 256 KiB 2-way URAM L2 |
| `rtl/pc_memory.sv` | Bridges PC memory clients (VGA, DMA, ROM) to `z86`'s coherent L2 port |
| `boards/kv260/rtl/` | DisplayPort scanout & audio (`z86_shared_scanout.sv`, `z86_dp_audio.sv`), AXI control/DMA (`z86_control.sv`), `BUFGCE` hardware debugger (`z86_hw_debug.sv`) |
| Dynamic PL0 overlays (`pl0-*.dtbo`, `75`–`150 MHz`) | Runtime clock switching + `REG_CLOCK_HZ` PIT/RTC/audio calibration via `z86-run --clock` |

See [`NOTICE`](../../NOTICE) for upstream attributions.

## Build

Vivado 2024.2 is required. `DEFINES` defaults to `Z86_PROFILE_LITE`. Run from the `z86_pc` repository root:

```sh
# Fast 79 MHz development build (Flow_RuntimeOptimized)
make -C boards/kv260 bitstream_fast RUN=dev79

# Recommended release build (CLOCK=115 routed, 100 MHz worst-case closed floor, dynamic 75-150 MHz PL0)
make -C boards/kv260 bitstream package RUN=kv260_115 CLOCK=115 \
    IMPL_STRATEGY="Performance_Explore" ALLOW_TIMING_FAIL=1
```

Outputs are written to `.build/kv260/<RUN>/`:
- `platform/build/`: utilization, timing, route-status reports, and `routed.dcp`
- `package/`: `z86-pc/{z86_pc.bit.bin,z86_pc.dtbo}`, `pl0-*.dtbo` (`75`–`150 MHz`), `boot0.rom`, `boot1.rom`, `TIMING.txt`, and `SHA256SUMS`

Install into the universal SD image with `Z86_KV260_APP_DIR` (see [`linux/README.md`](../../linux/README.md)), or copy `z86_pc.bit.bin` and `z86_pc.dtbo` to `/lib/firmware/z86-pc/kv260/` on the board.

## Routed Reference Result

- **Resources (`Z86_PROFILE_LITE`, `XCK26`):** `94,513` CLB LUTs (`80.7%`), `46,209` FFs (`19.7%`), `109.0 / 144` RAMB36 eq., `16 / 64` URAM288, `20` DSP48E2, `0` latches.
- **Timing:** `111.8 MHz` worst-case slow-corner Fmax (`+1.06 ns` setup margin at `100 MHz`, `WHS +0.007 ns`, `0` routing errors); room-temperature silicon runs up to `150 MHz` via `z86-run --clock`.
- **Vivado note:** On Vivado 2024.2.2, use `IMPL_STRATEGY="Performance_Explore"` (not `Performance_ExplorePostRoutePhysOpt`) for `XCK26` builds.
