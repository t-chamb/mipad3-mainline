# The board, its bootloader, and prior art

Reference material: where each fact about the board comes from, how the device tree is
checked, what the stock LK does with a kernel, and the port this one started from.

## Where each board fact comes from

| Item | Value | Source |
|------|-------|--------|
| RAM | 4 GB at 0x40000000 | iomem, stock /memory |
| Carve-outs in the DTS | vcore DVFS buffer 0x5ffff000+0x2000, minirdump 0x444f0000+0x10000 | stock /reserved-memory |
| Carve-outs LK adds | secos 0xffa00000+0x600000, fb 0xfcf00000+0x2b00000 (both no-map) | LK strings; absent from the 3.18 DTS |
| pstore | stock RAM console 0x44400000+0x80000 | stock /reserved-memory |
| Framebuffer | 1536x2048, 32 bpp, stride 6144 | stock fb0 |
| PSCI | 0.1 only, IDs 0x84000001..4; CPUs use "mt-boot" | stock /psci, /cpus |
| PMIC MT6397 | interrupt EINT5, level high | stock pwrap/mt6397pmic |
| DA9212 | i2c1 0x68, BUCKA enable on PMIC GPIO24, no interrupt | Xiaomi DTS |
| eMMC | vemc_3v3 + vio18, hs200 delay 26, hs400 delay 14, stock pin pulls/drives | stock mmc@11230000 and its pin states |
| SDIO (BCM4356 Wi-Fi) | REG_ON GPIO31, HOST_WAKE GPIO30, no supplies declared, 4 mA pins | stock sdio@11260000, bcmdhd node |
| Bluetooth | UART1 (ttyMT1), REG_ON GPIO32, DEV_WAKE GPIO28, HOST_WAKE GPIO37 | stock connectivity-bt, ro.btconfig.dev |
| Touch FT5x46 | i2c0 0x38, irq GPIO104, reset PMIC GPIO12 | stock + i2c list |
| Backlight LP8556 | i2c2 0x2c, enable GPIO103 | stock |
| Panel bias TPS65132 | i2c2 0x3e, enables GPIO8/GPIO13 | stock lcm |
| Fuel gauge / charger | bq27520 0x55; bq24297 0x6b, irq EINT105 falling | stock |
| Sensors (i2c4) | ak09916 0x0c (stock says ak09912), cm3232 0x10, ktd2026 0x30, bmi160 0x68 (irq GPIO14, chip ID 0xd3), 3x tmp103 0x70-72 | stock + i2c list + chip ID registers |
| Audio (i2c6) | rt5659 0x1b, tfa98xx 0x34/0x37 | stock |
| USB-C | tusb320 at 0x47 (the stock tree says 0x60), irq GPIO88 | i2c list |
| Hall sensors | GPIO116 cover (SW_LID); GPIO70 back, Xiaomi-only code 0x12 | stock gpio_keys |
| Volume keys | SoC keypad, key 1 = down, key 2 = up | stock keypad init map |

I2C controllers keep the stock numbering (`&i2cN` = same controller); on stock Linux the
bus number is N + 4 for `&i2c0` to `&i2c4`, and `&i2c6` is bus 9
([captures/i2c-devices.txt](captures/i2c-devices.txt)).

## Validation (no device needed)

These runs were made on 7.4-rc3 (`c44104f36`), the sensor check on 2026-11-27. None is
recorded for the rc7 branches the tablet runs now. The camera nodes came later; `dtc` also
warns about their two camsv `ports` nodes, the same pattern as the hdmi one
([camera-drivers.md](camera-drivers.md)).

- `dtc` 1.7.2: builds. The one warning comes from `mt8173.dtsi` (hdmi ports).
- `dt-validate` (dtschema 2026.9) against the 7.4-rc3 bindings:
  - `xiaomi,cappu` is not listed in `arm/mediatek.yaml`: needs a binding patch.
  - DA9212 binding requires an interrupt; the stock board wires none (the driver runs
    without one).
  - `mmsys` assigned-clocks: comes from `mt8173.dtsi`, not this board.
- Sensors (2026-11-27): the i2c4 nodes (`imu@68`, `magnetometer@c`, `led-controller@30`)
  add no warning to `dtc` or `dt-validate`, which does check them (a bogus property and
  `interrupt-names = "INT3"` are caught); every option of `cappu-sensors.config`
  survives `olddefconfig` with and without `cappu-camera.config`.
- Kernel (7.4-rc3 `c44104f36`, defconfig + `cappu-spike.config`): the Image is 26.6 MB
  against LK's 28 MB limit; its footprint ends at 0x41a80000.
  `spike/boot-spike.img` (11.8 MB) passes every LK check in the packer. The image is a
  local build product, not in this repository.

## What the stock LK does with the kernel (reverse engineered)

`lk.bin`, from the backup of the tablet's partitions, was loaded into Ghidra as ARM at
0x41e00000 (the 512-byte MTK header stripped, in a wrapper ELF). Both are local files, not
in this repository. `boot_linux_fdt` is at 0x41e1fd24:

- LK runs at 0x41e00000-0x41eb751c (image + BSS, from its startup code); the ATF log
  agrees ("Next image address = 0x41e00000").
- It copies the boot.img kernel to a fixed staging buffer at 0x45000000.
- It finds the DTB by scanning backwards from the end of that kernel for the FDT magic,
  so it takes the last DTB appended. It does **no** board-revision selection, unlike the
  Fire HD 10's LK, which ignores DTBs without the right `version` property.
- It gunzips the rest to `kernel_addr` (must be 512 KB aligned) with a **0x1c00000
  (28 MB) output limit**. A bigger Image means "decompress kernel image fail" and a hang.
- It copies the DTB to the tags address (0x4e000000), opens it with up to 1 MB of slack,
  then sets `/memory` (DRAM ranks, `tee_reserved_mem`), `/chosen` (initrd range,
  `atag,*`, `bootargs`) and adds `secos-reserved-memory` + `fb-reserved-memory` under
  `/reserved-memory` (helper at 0x41e0447c). **Any failure here aborts the boot**, so
  `/chosen`, `/memory` and `/reserved-memory` must exist, and `/reserved-memory` must not
  already contain nodes with those two names.
- It overwrites the root `model` with "MT8173" or "MT8176" from the chip ID (cosmetic).
- It tries an `odmdtbo` overlay; this device has no such partition.
- The 207 `mediatek,*` strings in LK belong to a separate DTB embedded in LK at 0x37d90
  (model "MT8173"), used by LK itself. It was extracted to `build/lk-embedded.dts`, a
  local file, not in this repository.

[`tools/mkspike-bootimg.sh`](../tools/mkspike-bootimg.sh) checks all of these before it
writes an image.

## Prior art: Ryan Brue's Fire HD 10 (suez, MT8173) port

The branches of `github.com/ryanabx/linux` are fetched into the local kernel tree as
`ryanabx/*`, and the board file is copied to `ref-mt8173-amazon-suez.dts`, a local file,
not in this repository. It boots mainline from the **stock** LK and BL31 of the same
generation, and it has already solved what this board needs:

| suez-track/workaround commit | Relevance here |
|---|---|
| `48d04343fa59` arm64: psci: let a platform power a CPU's domain after CPU_ON | SMP: the hook |
| `c56bc6cff81a` soc: mediatek: add the MT8173 CPU MTCMOS power sequences | SMP: the stock sequences, keyed on the machine compatible (add `xiaomi,cappu`) |
| `492c739bcd0a` dts: Describe the firmware as PSCI 0.1 | same choice as here |
| `d4ce646692c5` dts: disable the PSCI CPU idle state | same |
| `e986f6b6de89` soc: mediatek: mt8173: stop a display overlay left running by the bootloader | needed with DRM_MEDIATEK (stage 2) |
| `4a87648e82c7` watchdog: mediatek: Apply the driver's mode to a watchdog left running | LK-started watchdog |
| `cfd7817312d0` rtc: mt6397: provide the 32 kHz output as a clock (+ binding) | BCM4356 sleep clock |
| `5aad8eb6cec9`, `a02827d916fb` MT6397 power controller / poweroff | power-off (BL31 SYSTEM_OFF never returns) |
| `072fdf6319ef`, `828a47ddf9bc` suspend-to-RAM through the SPM | taken in the MT8176 form of the Nura port, see [bring-up-log.md](bring-up-log.md), "Deep sleep (2026-12-21)" |
| `devices/amazon-suez` `4c370bbd1ba0` ramoops "of every reboot" | ramoops at 0x90000000; recovery clears 0x44400000 |

They also found that the SMI larb driver gates the display clocks under LK's live
scanout as soon as it probes, which freezes the overlay. So stage 1 here keeps `smi_common`,
`larb0-5` and `iommu` disabled. That was true of stage 1 only: the device tree has enabled
the IOMMU, SMI common and all six larbs since 2026-11-22 ([bring-up-log.md](bring-up-log.md),
"Display behind the IOMMU, and Vulkan on the panel (2026-11-22)").
