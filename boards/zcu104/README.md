# z86 PC on the ZCU104

This builds the **`z86_pc`** bitstream for the AMD Xilinx **ZCU104** (`xczu7ev-ffvc1156-2-e`) using the 3-wide out-of-order **`Z86_PROFILE_FULL`** profile (`z86/rtl/z86_pkg.sv`: 16 KiB L1I, 16 KiB L1D, 512 KiB 4-way URAM L2, full IA-32 + 80-bit x87 FPU).

It shares the unified platform RTL and scripts in [`boards/kv260/`](../kv260/README.md), retargeted via [`prepare.py`](../kv260/scripts/prepare.py) with `--board zcu104`:

| Difference from KV260 | Reason |
| --- | --- |
| Part `xczu7ev-ffvc1156-2-e`, board preset `zcu104` 1.1 | ZCU104 PS configuration (DDR4, MIO, DisplayPort over PS-GTR) |
| Default `Z86_PROFILE_FULL` (`40` ROB, `16` RS, `16K/16K/512K`) | Uses ZCU104's 230,400 LUTs & 96 URAMs for full 3-wide P6 throughput |
| Four PL user LEDs (`GPIO_LED_0..3`, D5/D6/A5/B5) | Driven by the low four `debug_led` bits |
| No fan PWM (`TTC0 EMIO`) | KV260 carrier-only feature |

## Build

Vivado 2024.2 is required. Run from the `z86_pc` repository root:

```sh
# Fast 79 MHz development build (Flow_RuntimeOptimized)
make -C boards/zcu104 bitstream_fast RUN=dev79

# Recommended release build (CLOCK=115 routed, 100 MHz worst-case closed floor, dynamic 75-150 MHz PL0)
make -C boards/zcu104 bitstream package RUN=zcu104_115 CLOCK=115 \
    IMPL_STRATEGY="Performance_ExplorePostRoutePhysOpt" ALLOW_TIMING_FAIL=1

# Export Vivado XSA for Buildroot ZCU104 psu-init (see linux/README.md)
make -C boards/zcu104 xsa RUN=zcu104_115
```

Outputs are written to `.build/zcu104/<RUN>/`:
- `platform/build/`: utilization, timing, route-status reports, and `routed.dcp`
- `package/`: `z86-pc/z86_pc.bit.bin`, `z86-pc/z86_pc.dtbo`, `pl0-*.dtbo` (`75`–`150 MHz`), `boot0.rom`, `boot1.rom`, `TIMING.txt`, and `SHA256SUMS`

Install into the universal SD image with `Z86_ZCU104_APP_DIR` (see [`linux/README.md`](../../linux/README.md)), or copy `z86_pc.bit.bin` and `z86_pc.dtbo` to `/lib/firmware/z86-pc/zcu104/` on the board.

## Routed Reference Result

- **Resources (`Z86_PROFILE_FULL`, `XCZU7EV`):** `183,627` CLB LUTs (`79.7%`), `62,071` FFs (`13.5%`), `125.0 / 312` RAMB36 eq., `24 / 96` URAM288, `23` DSP48E2, `0` latches.
- **Timing:** `108.1 MHz` worst-case slow-corner Fmax (`+0.75 ns` setup margin at `100 MHz`, `WHS +0.001 ns`, `0` routing errors); room-temperature silicon runs up to `150 MHz` via `z86-run --clock`.
- **Hardware note:** Set ZCU104 `SW6` to `ON, OFF, OFF, OFF` for SD boot. DisplayPort scanout requires a native DisplayPort monitor or an active DP-to-HDMI adapter (passive DP++ adapters do not reply on AUX).
