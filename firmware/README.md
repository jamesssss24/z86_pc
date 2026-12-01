# `z86_pc` System & VGA BIOS Firmware

`z86_pc` loads two ROM images into the upper UMA window (`0xF0000–0xFFFFF` for `boot0.rom` and `0xC0000–0xC7FFF` for `boot1.rom`). Checksums and metadata are tracked in [`manifest.json`](manifest.json).

## 1. `boot0.rom` — System BIOS (`64 KiB`, `0xF0000–0xFFFFF`)

- **Upstream source:** Open-source **Bochs ROM BIOS** (`$Revision: 13073 $`, 2017-02-16) as configured for `ao486_MiSTer` (`BIOS-bochs-legacy`).
- **License:** **GNU Lesser General Public License v2.1 or later (LGPL-2.1-or-later)**.
- **Y2K / `SPEEDSYS` date fix:** Legacy `SPEEDSYS.EXE` scans `F000:0000..FFFA` for `"198"` or `"199"` to extract a BIOS copyright string and loops indefinitely on Bochs BIOS's `"(c) 2001-2017"` string at `0xCC04`. `boot0.rom` updates `0xCC04..CC07` (`2001 -> 1996`) and `0xFFF5..FFFC` (`06/02/26 -> 06/02/96`) and adjusts the 8-bit checksum byte at `0xFFFF` so the 64 KiB byte sum remains `0x00`.
- **PCI BIOS installation-check stub (Windows NT 4.0 `ATAPI.SYS`):** Windows NT 4.0 `NTDETECT.COM` queries `INT 1Ah AX=B101h` to advertise a PCI bus to `HAL.DLL`; without it, `ATAPI.SYS` receives `0` instead of `2` (`PCI_INVALID_VENDORID`) from `ScsiPortGetBusData(PCIConfiguration)` and falls back to `AtapiOnly=1` (`STOP 0x7B INACCESSIBLE_BOOT_DEVICE`). `boot0.rom` redirects the `INT 1Ah` entry at `0xFE6E` to a 35-byte stub in zero-padding at `0xC800..0xC822` that answers `AX=B101h` (`AH=0x00`, `AL=0x01` mechanism 1, `BX=0x0210` rev 2.1, `CX=0x0000` last bus 0, `EDX="PCI "`, `CF=0`) and chains all other `INT 1Ah` calls back to the original Bochs BIOS handler at `0xFE72` (checksum updated at `0xFFFF`).
- **Reproducing the patches from an unmodified Bochs/ao486 `boot0.rom`:**
  ```sh
  python3 -c '
  from pathlib import Path
  b = bytearray(Path("boot0.rom").read_bytes())
  b[0xcc04:0xcc08] = b"1996"
  b[0xfff5:0xfffd] = b"06/02/96"
  # 35-byte INT 1Ah AX=B101h stub at 0xC800 (chains non-B101h to original 0xFE72)
  stub = bytes.fromhex(
      "3d01b174071e6031c0e96636b80100bb100231c966ba504349205589e5836606fe5dcf"
  )
  b[0xc800:0xc800 + len(stub)] = stub
  b[0xfe6e:0xfe72] = bytes.fromhex("e98fc990")  # jmp near 0xC800; nop
  b[0xffff] = (b[0xffff] - (sum(b) & 0xff)) & 0xff
  assert (sum(b) & 0xff) == 0
  Path("boot0.rom").write_bytes(b)
  '
  ```

## 2. `boot1.rom` — VGA / SVGA Option ROM (`32 KiB`, `0xC0000–0xC7FFF`)

- **Upstream source:** Tseng Laboratories **ET4000 V8.00N** (`05/15/95`) VGA BIOS, matching the ET4000-compatible SVGA register set implemented in `rtl/pc/soc/vga.v` (as used by `ao486_MiSTer` and `z486_MiSTer`).
- **Licensing note:** Unlike the open-source `z86` CPU RTL, `z86` clean-room microcode (`z86/microcode/`, Apache-2.0), `z86_pc` platform RTL, and `boot0.rom` (LGPL-2.1), `boot1.rom` is a third-party legacy Tseng Labs option ROM. For purely open-source standard-VGA (`320×200`, `640×480`, `720×400` text) deployments without ET4000 SVGA modes, replace `boot1.rom` with an LGPL **Plex86/Bochs VGABIOS** (`VGABIOS-lgpl-latest.bin`, padded to 32 KiB) at runtime via `--vgabios` / `z86-run`.
