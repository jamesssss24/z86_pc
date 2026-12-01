# Universal z86 SD boot script for both Kria KV260 and ZCU104.
# KV260 boots from QSPI U-Boot (devnum=1, card1_name set) and ignores boot.bin/u-boot.itb on SD.
# ZCU104 boots from SD U-Boot (devnum=0, card1_name unset) using boot.bin/u-boot.itb on SD.

test -n "${devnum}" || setenv devnum 0
test -n "${distro_bootpart}" || setenv distro_bootpart 1

setenv z86_dtb zynqmp-zcu104-revC.dtb
setenv z86_console "ttyPS0,115200"
setenv z86_root "/dev/mmcblk0p2"

if test "${devnum}" = "1" || test -n "${card1_name}"; then
    setenv z86_dtb zynqmp-smk-k26-revA-sck-kv-g-revB.dtb
    if test "${card1_rev}" = "A" || test "${card1_rev}" = "Z"; then
        setenv z86_dtb zynqmp-smk-k26-revA-sck-kv-g-revA.dtb
    fi
    setenv z86_console "ttyPS1,115200"
    setenv z86_root "/dev/mmcblk1p2"
fi

if part uuid mmc ${devnum}:2 z86_rootuuid; then
    setenv z86_root "PARTUUID=${z86_rootuuid}"
fi

setenv bootargs "root=${z86_root} rw rootwait earlycon console=${z86_console} console=tty1 fbcon=font:TER16x32 audit=0 loglevel=6 clk_ignore_unused uio_pdrv_genirq.of_id=generic-uio cma=800M video=DP-1:1920x1080@60e"
echo "z86 universal boot: dtb=${z86_dtb} root=${z86_root} console=${z86_console}"

if load mmc ${devnum}:${distro_bootpart} 0x18000000 /Image && load mmc ${devnum}:${distro_bootpart} 0x40000000 /${z86_dtb}; then
    booti 0x18000000 - 0x40000000
fi

echo "z86 SD boot failed"
