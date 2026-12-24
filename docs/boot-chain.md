# The boot chain and what a boot menu can hook into

Gathered on 2026-12-23 to decide how the multi-boot menu should start each system: a menu
in the bootloader (LK, MediaTek's counterpart of Qualcomm's ABL) or a Linux loader that
starts each system's own kernel with kexec. It became the second: a kexec loader, which
sits in the boot slot since 2026-12-24 ("Which slot LK starts" below).

## The chain

BROM (mask ROM) → preloader (eMMC `boot0`) → ARM Trusted Firmware and the TEE (`tee1`,
`tee2`) → LK (`lk`, 512 KiB) → the boot image in `boot` or `recovery`.

| item | finding | from |
|---|---|---|
| chip | MT8176, hardware code 0x8176 | mtkclient, 2026-08 |
| secure boot (SBC) in the fuses | **enabled**: target config 0x1, and LK reports `hw_sbcen = 1` to the kernel | mtkclient; `/proc/device-tree/chosen/atag,masp` (layout `struct masp_tag` in the 3.18 kernel's `masp/asfv2/module/sec_mod.h`) |
| SLA, DAA, root certificate, memory read and write authentication | all off | mtkclient, 2026-08 |
| BROM download mode | reachable (a volume key held while USB is plugged in); mtkclient's kamakiri exploit runs | mtkclient logs in `~/Projects/mipad_3_cappu` (the preloader was restored that way) |
| preloader | signed: `GFH_FILE_INFO` sig_type 3 with a 292-byte signature; carries `GFH_BL_SEC_KEY`, an RSA-2048 key (exponent 65537) for the next stage | `mmcblk0boot0` |
| LK | 292588 bytes of code behind the usual 512-byte header (no signature header of its own); two 256-byte blocks after the image at 0x48000 and 0x49000, of signature size; logs `dump sw sbc:%x, sw sdl:%x , hw sbc: %d` and passes `androidboot.secureboot=` | `lk` |
| seccfg | all zeros; neither the preloader nor LK reads it for any decision | `seccfg`, both images |
| ATF and TEE | `tee1` and `tee2` are identical: an `atf` image (54784 bytes) and a `tee` image (2530816 bytes, load address 0x400000), each behind the 0x58881688 header and both **encrypted** (7.94 to 7.95 bits of entropy per byte, header bytes `EET KTM `); the preloader decrypts them at boot | `tee1`, `tee2` |
| BROM | dumped on 2026-12-23 through mtkclient's kamakiri payload: 128 KiB, code up to 0xddd4, ARM vectors (kept in the backup directory, not here) | BROM mode |

Copies of `boot0`, `boot1`, `lk`, `seccfg`, `oemkeystore`, `secro`, `tee1`, `tee2` and
`para`, each compared with the partition after reading, are in
`/storage/backups/mipad3-bootchain-2026-12-23/` with a `SHA256SUMS` (not in this
repository).

## The eFuses

The kernel's efuse driver (`efuse@10206000`, `/sys/bus/nvmem/devices/nvmem0`) reads a
4 KiB window of the eFuse controller from the normal world; 38 of its 1024 words are not
zero (0x000, 0x040-0x047, 0x060, 0x090-0x0af, 0x100-0x107, 0x120, 0x128, 0x138,
0x140-0x147, 0x170-0x18b, 0x200, 0x220-0x22f, 0x380-0x387, 0x4b8, 0x528-0x537). Two reads
gave the same bytes. The copy is in the backup directory; the values are not reproduced
here, as the chip's unique IDs are among them.

- 0x090-0x0af is the SHA-256 of the preloader's `GFH_BL_SEC_KEY` block (524 bytes), exactly:
  the secure boot root key the BROM trusts is that RSA-2048 key, and its hash is readable
  from Linux.
- LK passes only three of those eight words on in `atag,masp` (`sbc_pubk_hash` words 0, 1
  and 7; the others are zero there).
- Read again through mtkclient's download agent in BROM mode (secure world) on
  2026-12-23: all 1024 words are the same as in Linux's read, so the normal world sees the
  whole window. The SBC enable bit is word 0x060, bit 1, and it is set.

The preloader's SBC check reads the enable bit from eFuse word 0x060 (bit 1). LK's
signature is not made with the root key but with a second key inside the preloader; see
the next section.

## What each stage checks (from the code, 2026-12-23)

- **The BROM checks the preloader** whenever SBC is on: SHA-256 over the image from the GFH
  to the signature (0x2517c bytes here), then raw RSA-2048 (e = 65537, numbers as 16-bit
  little-endian words, most significant word first) over the 256-byte signature at the end
  of the 0x124-byte trailer; the 32-byte digest must appear as words 1 to 16 of the
  result. The key is the 524-byte `GFH_BL_SEC_KEY` body, whose SHA-256 must equal
  eFuse 0x090-0x0af. Checked offline with an independent implementation: the stock preloader
  verifies, one flipped bit fails. The BROM boots from eMMC, SPI-NOR or SD, in that order
  (no NAND), and checks the preloader on every boot. Its USB download mode (0E8D:0003) is
  where mtkclient's kamakiri exploit runs.

- **The preloader checks LK** whenever SBC is on: RSASSA-PSS with SHA-256 (32-byte salt)
  and an RSA-2048 key of its own (e = 65537, not the `BL_SEC_KEY` block), over the `lk`
  partition's first `(dsize + 0x200)` bytes rounded up to 4 KiB (0x48000 here), header
  included, with the signature right behind them. Checked offline with the `cryptography`
  library: the stock image verifies, and one flipped bit makes it fail. The second
  signature-sized block (at 0x49000) is not read. A flag in `secro` could skip the check;
  `secro` is signed with the same key and says to check.
- **The preloader checks and decrypts ATF and the TEE**: each image is verified with
  RSASSA-PSS against a second key and decrypted by the GCPU with the SoC's hardware key, so
  they can be decrypted only on the tablet (the algorithm is the one mtkclient implements).
- **LK checks nothing it boots.** Its verified-boot code never sets a state other than
  green, it never reads `seccfg`, and fastboot reports `unlocked: yes` as a constant. The
  orange and red paths in its strings cannot be reached. Any well-formed boot image in
  `boot` or `recovery` is started: version 0, a gzip-compressed arm64 `Image` with an
  appended device tree, the decompressed kernel at most 28 MB at a 512 KiB-aligned address,
  the header's command line cut to 99 characters. There is no `fastboot boot`.

A patched LK is therefore refused unless it is signed with Xiaomi's key. A menu has to
come after LK: a second stage that LK starts like any boot image.

## What a second stage gets from LK

- AArch64 at EL2 (LK enters it through ATF's SMC 0x82000200), x0 = the device tree, MMU
  and caches off, interrupts masked. BL31 stays resident and provides PSCI.
- The device tree LK built: `/memory` from the preloader's DRAM information (which a later
  stage cannot see), `secos-reserved-memory` and `fb-reserved-memory`, `model` = MT8176,
  and in `/chosen` the `atag,*` records (boot mode in `atag,boot`), `bootargs` with the
  serial number and boot reason, and the initrd. A second stage should pass this tree on,
  not rebuild it; `kexec_file_load` does that.
- The display still running: 1536x2048, 32 bpp, stride 6144, framebuffer at 0xfcf00000
  inside a 0x2b00000 reservation, backlight on.
- The watchdog still running. Xiaomi has not published LK's source for this tablet. BROM mode would recover
a bad write, but there is no way to make a patched LK boot. Unlocking the bootloader only
lets LK start unsigned boot images.

## Which slot LK starts

LK chooses between fastboot, the boot slot and the recovery slot, and passes the boot mode
it used in `/chosen/atag,boot` (the third little-endian word; the mode numbers are those of
`mt_boot_common.h` in the 3.18 kernel). The two RTC flags are the ones the vendor kernel
sets, and LK clears a flag when it acts on it.

| what LK finds | where it goes | boot mode passed |
|---|---|---|
| RTC_PDN1 bit 13 (`rtc_mark_fast`, the vendor kernel's `reboot bootloader`) | fastboot | none, no kernel is started |
| RTC_PDN1 bits 5:4 = 01 (`rtc_mark_recovery`, the vendor kernel's `reboot recovery`) | the recovery slot | 2 (`RECOVERY_BOOT`) |
| a `boot-recovery` message (bootloader control block) in the `misc` partition | the recovery slot | 2 |
| Volume Down held at power-on | fastboot | none |
| Volume Up held at power-on | the recovery slot | 2 |
| a charger plugged into a tablet that is off (also a power-off with the cable in) | the boot slot | 8 (`KERNEL_POWER_OFF_CHARGING_BOOT`, KPOC) |
| none of these | the boot slot | 0 (`NORMAL_BOOT`) |

Alarm starts (7) and the other modes that start a kernel load the boot slot as well; only
mode 2 means the recovery slot. LK reads the `misc` message before the keys. A cold
power-on without a key therefore always loads the boot slot.

Where the images are since 2026-12-24:

| slot | partition | image |
|---|---|---|
| boot | GPT entry 7, `boot` (`mmcblk0p7`) | the boot menu: the mainline kernel (7.4.0-rc7-00134-gf3f84e86b395) with the helper's kexec loader, `spike/boot-loader2.img` |
| recovery | GPT entry 8, `recovery` (`mmcblk0p8`) | LineageOS 19.1's boot image, 3.18 kernel with patch 0004 ([../lineageos-19.1/README.md](../lineageos-19.1/README.md)) |

From 2026-12-20 to 2026-12-24 it was the other way round: 19.1 in the boot slot and the
menu in the recovery slot. A power-on then went to 19.1 unless Volume Up was held, and a
restart reached the menu only because the systems set the RTC's recovery flag. A permanent
`boot-recovery` message in `misc` would have made LK load the recovery slot at every
start, but LK reads it before the keys, so Volume Down would no longer have reached
fastboot, and 19.1 would have needed another way in. The slots were swapped instead:

- power-on without a key: the menu, which starts its default entry (LineageOS 24) after
  5 s; Volume Up: LineageOS 19.1; Volume Down: fastboot;
- a plain restart from any system: the menu;
- `reboot recovery` (the power menu's "restart to recovery"): LineageOS 19.1 from every
  system. 19.1's own kernel sets the RTC's recovery flag, which now means 19.1 itself; the
  mainline kernel's `cappu-spike` maps the word to `lineage19`. The menu's "LineageOS 19.1"
  entry restarts the same way;
- `reboot bootloader`: fastboot;
- charging while off (KPOC loads the boot slot): the menu shows a charging screen
  ([multiboot.md](multiboot.md)). 19.1's own charging mode, which a power-off with the
  cable in used to start from the boot slot, is no longer reached.

LK passes `RECOVERY_BOOT` to the 19.1 kernel it now loads from the recovery slot, and that
kernel then behaved as a recovery (no screen blanking, no suspend); patch 0004 takes the
mode as a normal boot. The mainline kernel needs no layout setting: `cappu-spike` reads the
mode LK started the menu in from `atag,boot` (mode 2 means the menu is in the recovery
slot, anything else the boot slot) and sets the RTC flags to match. kexec passes LK's
`/chosen` on, so a system the menu started sees the same mode. It logs, for example,
"cappu-spike: LK started the menu in boot mode 0: the menu is in the boot slot". The same
kernel works with either layout.

Volume Down at power-on always reaches fastboot. From there,
`fastboot flash boot spike/boot-loader2.img` and `fastboot flash recovery IMAGE` (19.1's
recovery-slot image) put this layout on the tablet; flashing 19.1's old boot image to
`boot` and the old menu image to `recovery` brings back the earlier one.

## A kexec loader as the second stage: the facts it depends on

| requirement | state |
|---|---|
| all CPUs but one offline through PSCI CPU_OFF | works with the stock BL31 (PSCI 0.1, `cpu_off` in the device tree): cpu3 (Cortex-A72) and cpu5 (Cortex-A53) taken offline and back online on LineageOS 24, 2026-12-23. PSCI 0.1 has no AFFINITY_INFO, so the kernel cannot confirm that a CPU is dead |
| kexec in the kernel | `CONFIG_KEXEC` and `CONFIG_KEXEC_FILE` are off in the running kernel (`cappu-trim.config`) |
| kexec_file_load on arm64 | takes an uncompressed `Image`; the device tree passed on is the one LK gave the first kernel (`/sys/firmware/fdt`), with `/chosen` rewritten, so the `atag,*` nodes and the memory layout carry over |
| devices quiet at the jump | shutdown handlers: mediatek-drm and the CMDQ mailbox have them; the GPU, the video codecs, mtk-sd, the IOMMU, mtu3 (USB) and the watchdog do not. A loader kernel without the GPU and codecs leaves only USB and the eMMC to stop; the USB gadget can be unbound from user space first |
| hardware watchdog | mtk_wdt marks a watchdog that is already running (`WDOG_HW_RUNNING`), so the next kernel keeps feeding it |

## What the kexec tests showed (2026-12-23/24)

The loader kernel is the usual one with `cappu-kexec.config` (`CONFIG_KEXEC_FILE`); the
helper calls `kexec_file_load()` itself, so no kexec-tools are needed
(`tools/multiboot/cappu-kexec.c` is the stand-alone test program).

- The jump works with the stock BL31: no PSCI warnings in the new kernel, `/chosen`
  has `linux,booted-from-kexec`, the `atag,*` nodes and the memory layout are there, eMMC, USB, Wi-Fi, Bluetooth and the GPU come up.
- The hardware watchdog keeps running through it and the next kernel takes it over.
- The panel did not come back at first: the old kernel's shutdown left the TPS65132
  bias regulator with its enables low, and that chip does not answer on I2C then, so its
  registration failed with `-ENXIO` and the display waited for it for ever. Fixed in the
  kernel (`regulator: tps65132: do not read a shut-down chip at registration`: while
  every enable is low it reports the cached voltage and keeps a new one until it is
  enabled). With that, both rails were at 5.6 V and DSI connected after a kexec.
- LineageOS 24's first-stage init runs from a kexec'd kernel: LineageOS 24 booted
  completely from the menu's default on 2026-12-24.
- Ubuntu with its packaged kernel and initramfs-tools initrd runs from the menu.

The menu that does this is described in [multiboot.md](multiboot.md), "Boot entries and
kexec".
