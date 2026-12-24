# Bring-up log

Findings in the order they were made, from 2026-11-21 to 2026-12-24; where a later section
says otherwise, the later one is right. The current how-tos are in [building.md](building.md),
[multiboot.md](multiboot.md), [lineageos-24.md](lineageos-24.md) and [ubuntu.md](ubuntu.md).
Until 2026-12-21 this log was part of the README, and kernel commits and other files cite its
section titles, so the titles are kept as they were. Absolute paths (`/mnt/aosp/...`,
`/ssd/...`) are those of the machine the work was done on.

## Stage 1 boot spike

The plan from before the first boot. "First boot results" below says what changed: LK keeps
only 99 characters of the command line, and it has no `fastboot boot`.

1. Build the kernel: `tools/build-cappu.sh` (defconfig + `cappu-spike.config`,
   other SoC platforms dropped to stay under 28 MB).
2. Pack: `tools/mkspike-bootimg.sh` writes `spike/boot-spike.img` (a local file, not in this
   repository). It writes a header v0 image with the stock fields: base 0x40000000, kernel
   0x40080000, ramdisk 0x49000000, tags 0x4e000000, page 2048, board "1479347649". It also
   builds a static toybox initramfs with a shell on the USB serial gadget. Keep
   `bootopt=64S3,32N2,64N2` in the command line: LK reads it to start the kernel in 64-bit
   mode.
3. Command line:
   `bootopt=64S3,32N2,64N2 console=ttyGS0 console=tty0 clk_ignore_unused pd_ignore_unused regulator_ignore_unused maxcpus=1 rdinit=/init loglevel=8`
4. `fastboot boot spike/boot-spike.img` (RAM only), then on the host `screen /dev/ttyACM0`.
   Expected first signs, in order: fbcon text on the panel, then a USB serial device on
   the host carrying the kernel log, then a shell, then the eMMC partitions listed.
5. If neither the panel nor USB shows anything, boot the spike again and read
   `/sys/fs/pstore`. On the display side, try format `a8b8g8r8` or the second buffer
   (offset 0xc00000).

## Open questions, in the order they will bite

The plan from before the first boot. All four were answered later: SMP in "State on
2026-11-22: SMP, Wi-Fi, charger, shell, and a loop without LineageOS", the framebuffer in
"Display on mainline: fixed", the watchdog in "First boot results", the OPPs in "CPU
frequency scaling and thermal".

1. **Secondary CPUs will not come up with PSCI alone.** The stock "mt-boot" method
   (`drivers/misc/mediatek/base/power/mt8173/mt_psci.c`) calls PSCI CPU_ON, then the
   kernel powers the core itself through the SPM MTCMOS registers
   (`spm_mtcmos_ctrl_cpu()` in `mtcmos.c`). This firmware's CPU_ON only records the entry
   point: the stock ATF log (`atf_last.txt`, a local file not in this repository, from
   `/proc/atf_log/atf_last`) shows `mt_on[cluster:cpu], entry 10103c` for every bring-up,
   with 0x10103c being the ATF warm-boot entry in SRAM. The same log shows the ATF
   (MediaTek fork of TF-A v1.0, built 2018-04-18) entering the kernel at EL2 at 0x40080000
   with the DTB at 0x4e000000. The first boot uses `maxcpus=1`; the fix is the two suez
   commits in [board.md](board.md), "Prior art: Ryan Brue's Fire HD 10 (suez, MT8173)
   port".
2. **Which framebuffer is on screen** and its pixel order.
3. **Watchdog**: if LK leaves it running, the driver's probe handles it. The suez fix
   `4a87648e82c7` covers the mode bits.
4. **MT8176 OPPs**: MT8176 is a higher-clocked bin of MT8173. cpufreq stays off until
   the OPP table and the DA9212 and vpca15 wiring are checked against stock `mtcpufreq`.

## Stage 2 (after a first boot)

The plan from before the first boot. Its items were taken up in "Display on mainline DRM:
dual-link DSI works" and "Display behind the IOMMU, and Vulkan on the panel" (panel,
backlight, display stack), "State on 2026-11-22: SMP, Wi-Fi, charger, shell, and a loop
without LineageOS" (Wi-Fi), "The rest of the hardware" (Bluetooth, audio, TUSB320 role
switching), "Brightness and lights" (KTD2026) and "GPU on mainline: renders correctly"
(GPU).

- **Panel:** the DSI panel needs a panel-simple or NT35523 driver, plus the Sharp init
  sequence from the stock `nt35523_wqxga_dsi_vdo_sharp` LCM driver.
- **Backlight:** the LP8556 needs a fixed regulator on GPIO103 for its enable, plus the
  stock ROM register values.
- **Display stack:** DRM_MEDIATEK, with SMI/IOMMU re-enabled and the suez overlay-stop
  initcall.
- **Wi-Fi/BT:** the BT RTS/CTS pin mux; the MT6397 RTC 32 kHz clock (suez `cfd7817312d0`).
  The BCM4356 needs that clock for Wi-Fi and BT. Stock turns it on through
  `rtc_gpio_enable_32k()`, which clears RTC_CON.F32KOB.
- **Audio:** an RT5659 + TFA98xx machine driver.
- **Smaller items:** TUSB320 role switching; KTD2026 LED channels.
- **GPU:** `powervr.exp_hw_support=1` and firmware `rogue_4.40.2.51_v1.fw` from
  `gitlab.freedesktop.org/imagination/linux-firmware` (branch `powervr`). The suez tree
  also has `385943d589d6` drm/imagination: wait for the firmware's interrupts before
  stopping it.

## First boot results (2026-11-21)

7.4-rc3 boots to userspace from the recovery partition through the stock LK; the log is in
`spike/runs/20261121-123954/console.txt` (a local file, not in this repository). Working:
eMMC (HS400, 58.2 GiB, 31 partitions), USB device mode (g_serial enumerates as
`0525:a4a7`), MT6397 PMIC with regulators, power key and RTC, DA9212, bq27520, power
domains, watchdog handover to mtk_wdt.

What it took (each of these alone stopped a boot or made it look dead):

1. **LK keeps only the first 99 characters of the boot image command line.** Everything
   after that was silently dropped: maxcpus=1, the *_ignore_unused flags, and the
   initcall blacklist (so efifb/fbcon cleared the screen). The command line is now built
   in (`CONFIG_CMDLINE` + `CMDLINE_FORCE`), and the boot image carries only `bootopt=`.
2. **LK has no `fastboot boot`.** Test from recovery: `fastboot flash recovery
   spike/boot-spike.img`, then `fastboot oem reboot-recovery`.
3. **LK hands over with its own watchdog running** (two stages of 15 s, WDT_MODE 0x5d; the
   "halted payload that sat for minutes" of 2026-11-21 was reset after 36 s, the journal
   shows). `cappu-spike.c` (early_initcall) arms it the stock way, one stage with the
   external reset bit set. Without that bit the reset wedges the board.
4. **The earlycon hack is slow** (it scrolls 12 MB of uncached memory per line); it is off
   by default.

Hands-off log loop: `spike-loop.sh --skip-los-setup` (an earlier version of
`tools/spike-loop.sh`; that version is not in this repository). It flashes the spike to
recovery and boots it. The spike reboots itself (init after 25 s, panic=5, or the
watchdog on a hang). LineageOS then boots; its boot image reserves 0x90000000 + 0xc0000 and
runs 3.18 ramoops over it. The spike's console zone (0x9007f000, 64 KB) comes back as
`/sys/fs/pstore/console-ramoops`, which the script saves in `spike/runs/<time>/`.
Validated with `canary/canary2.S`: 4096 bytes through a watchdog reset with 0 bit errors.

Open after the first boot:
- bq24297 charger: `unable to lock HW IRQ 105`. EINT105 needs a GPIO pinmux entry.
- SDIO Wi-Fi: `sdio-pwrseq` deferred, "reset control not ready".
- Display: not yet tested with the full command line. Next: simplefb (a8b8g8r8) plus fbcon.
- SMP: port the suez MTCMOS commits, and describe all six MT8176 cores (4 A53 + 2 A72).

## Display on mainline: fixed (2026-11-21)

Symptom: Mi logo, then black with the backlight on, from every spike. Found with a
display-state tracer (`cappu-spike.c` + hooks after every driver probe and initcall).
The run logs are in `spike/runs/`.

Cause, in `drivers/pmdomain/mediatek/mtk-pm-domains.c`:
1. At registration, the power controller re-runs the full power-on sequence on every
   domain, including MM, which LK leaves running its display (DIS_PWR_CON 0xd, OVL0
   enabled, DSI0 in video mode). That sequence resets MMSYS.
2. Its first probe defers (`-517`). The mfg_async domain-supply, the DA9212 BUCKB,
   is not registered yet. The deferral cleanup then powers off every domain it added,
   MM included.

Fix (bring-up patch in the 7.4 tree, not upstreamed yet): a domain that is already on at
registration is taken over. That takes only its regulator and clock references, with
no power sequence. It is also left on, references included, through a probe-deferral
cleanup. Result: LK's pipeline keeps running (frame counters advance), simplefb +
fbcon draw on the panel, and kernel text is visible. The pixel format is a8b8g8r8.

## State on 2026-11-22: SMP, Wi-Fi, charger, shell, and a loop without LineageOS

Working on the spike (7.4-rc3 + local patches), verified over its USB serial shell:

| Item | Result |
|---|---|
| CPUs | all six online at boot: CPU0-1 A53, CPU2-3 A72, CPU4-5 A53 |
| Wi-Fi | BCM4356 on SDIO (SDR104), stock firmware 7.43.184.m2.1 as `brcmfmac4356-sdio`, `wlan0` |
| Charger | bq24297 probes, interrupt on EINT105; init switches charging on |
| Fuel gauge | bq27520 (capacity, voltage, current) |
| Shell | `cappu-helper console` on ttyGS0, driven from the host by `spike-shell.py` |
| Display | kernel console on LK's framebuffer (simplefb), see above |

How each was done:
- **SMP**: the suez commits `48d04343fa59` (PSCI hook) and `c56bc6cff81a` (CPU MTCMOS
  sequences), with `xiaomi,cappu` added and the table extended to CA7 CPU2/CPU3
  (0x21c/0x26c, 0x220/0x274, status bits 11/12). The DTS adds `cpu@2`/`cpu@3`. The A72s
  must start at boot: hot-plugging one later is refused ("Detected conflict for
  capability 82 (Spectre-v2)"). A reset with all cores powered leaves nothing behind
  (SPM PWR_STATUS is 0x0600634c again at the next early_initcall).
- **Wi-Fi**: `CONFIG_RESET_GPIO=y` (pwrseq_simple with one reset GPIO needs it), cfg80211
  and brcmfmac built in, firmware and `bcm94356wlsagbl_gpio_hwoob.txt` from the stock
  vendor image in the initramfs.
- **Charger**: pinmux GPIO105 as GPIO for the interrupt; `disable-reset` keeps LK's
  setup (a register reset drops the input limit and drained the battery); LK hands over
  with charging off, so init writes `Fast` to `charge_type`. On a PC port (500 mA) the
  spike nets about +50 mA with the backlight on, +95 mA with it off (GPIO103 low).
- **Long-press reset**: `mediatek,long-press-mode = <1>` on the PMIC keys; without it
  the driver disables the reset and a stuck kernel can only be stopped by a flat battery.
- **Init helper**: `tools/cappu-helper.c` (static): console on a tty with a controlling
  terminal, dead-man restart, clean restart. A shell-script version of the tty loop failed
  every write with EINVAL.

### Test loop (`tools/spike-loop.sh`)

LineageOS is no longer in the loop. The spike kernel sets LK's "reboot to bootloader"
flag at every boot (RTC_PDN1 bit 13, what the vendor `rtc_mark_fast()` sets; LK clears
it when it acts on it), so every exit from the spike lands in fastboot: restart, panic,
watchdog, long-press. The loop then flashes recovery, runs
`fastboot oem reboot-recovery`, and drives a session over the serial shell; fastboot to
saved session takes about 15 s. The previous spike boot's log is in the spike's own
`/sys/fs/pstore/console-ramoops-0`. An older spike without the flag is handled by
writing the RTC bit through the PMIC wrapper with `devmem` (in the script).

To go back to LineageOS use `tools/spike-park.sh`: it puts the BCM4356 in reset
(GPIO31/GPIO32 low), restarts into fastboot and runs `fastboot reboot`.

Open: a direct reset from a spike that had Wi-Fi up into LineageOS gave a 16 s boot loop
(preloader on USB every 16.4 s, never reaching LineageOS's USB). Suspected cause: the
warm reset does not power-cycle the BCM4356 and bcmdhd only raises WL_REG_ON. Not
proven; the park script avoids the path.

## GPU on mainline: renders correctly (2026-11-22)

- **Kernel**: `CONFIG_DRM_POWERVR=y`, `powervr.exp_hw_support=1`, firmware
  `powervr/rogue_4.40.2.51_v1.fw` in the initramfs. Probe log: "Running on unknown
  hardware; expect issues", "FW version v1.1 (build 6976702 OS)", "Initialized powervr
  1.0.0". `/dev/dri/card0` and `renderD128` appear; the mfg power domains come up with
  the DA9212 BUCKB at 1.0 V.
- **Userspace**: Alpine 3.24 aarch64 packages unpacked as archives into
  `/mnt/aosp/mainline/userspace/root` (`apk-fetch.py`: no chroot, nothing from the
  packages runs on the host). `mk-vk-list.py` puts the PowerVR ICD
  (`mesa-vulkan-imagination` 26.1.6), the loader, `vulkaninfo`, `vkcube` and their ELF
  dependency closure (30 files, 21 MB) into the initramfs. The boot image is 18.7 MB.
- **Result**: with `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1`, `vulkaninfo` reports "PowerVR
  Rogue GX6250", Vulkan 1.2.354, "Imagination open-source Mesa driver".
  `userspace/tests/vk_tri.c` (cross-built against the Alpine musl and loader) renders
  a triangle offscreen at 64x64 and at 1024x1024; every sampled pixel matches the expected
  value exactly, and the 1024x1024 result is copied to `/dev/fb0`.
- **Next for on-screen Vulkan**: Mesa pairs `mediatek,mt8173-gpu` with the
  `mediatek,mt8173-mmsys` DRM device for VK_KHR_display, so that needs the real display
  driver. [captures/lk-display-registers.txt](captures/lk-display-registers.txt) holds
  the registers of LK's running pipeline (dump them again with `cappu-helper dump ADDR
  LEN`):
  OVL0 -> COLOR0 -> AAL -> OD -> RDMA0 -> UFOE (START | LR_EN) -> SPLIT1 -> DSI0 + DSI1.

### USB power in the spike (solved 2026-11-22)

Symptom: from 16:39 on 2026-11-22 every spike session ran on battery (bq24297
`f_pg_stat=0`, `f_vbus_stat=0`, MT6397 CHRDET 0, gauge -500 to -700 mA) while USB 2.0
data worked, and LineageOS charged on the same cable.

Cause: the stock kernel's USB-C driver (`drivers/misc/type-c/ti_i2c_tusb320.c`) can
leave the TUSB320 with its CC terminations switched off. Its shutdown hook reselects UFP;
the detach interrupt that causes runs the driver's "back to DRP" sequence in the IRQ
thread, which sets `DISABLE_RD_RP` (register 0x45 bit 2), sleeps 100 ms and only then
clears it. The restart wins that race. The chip stays powered through the reset and
keeps its registers, so whatever boots next (LK, fastboot, the spike) presents no Rd, the
USB-C host port sees nothing attached and supplies no VBUS. LineageOS repairs it at its
next boot because its probe rewrites the register. Found state: `reg45=0x04`,
`regA=0x10`, both CC lines reported as an audio accessory (`reg9=0xf0`). Clearing the
bit and restarting detection gave `reg8=0x30 reg9=0xa0` (sink on a 3 A port) and VBUS
within a second.

This is a bug in the daily driver too, not only a spike problem: after a LineageOS
reboot or power-off, a USB-C to USB-C charger or host port may not supply power until
LineageOS has booted again. A-to-C cables are not affected (VBUS is always on).

Two more things were in the way of even seeing it:

- The TUSB320's bus (i2c@11013000, `/dev/i2c-4`) was dead. LK leaves GPIO34/35 (RT5659
  1.8 V and LDO enables) muxed to PCM0, so the codec is unpowered, and the unpowered
  codec holds SDA/SCL low. Either rail on frees the bus. The DTS now has both as
  always-on fixed regulators.
- An earlier note here blamed missing pull-ups after reading "pins 100/101 low" from
  0x10005260. That register is PULLSEL, not DIN. MT8173 GPIO offsets: DIR 0x000,
  PULLEN 0x100, PULLSEL 0x200, DOUT 0x400, DIN 0x500, MODE 0x600 (16 pins per register
  at 0x10 spacing, MODE 5 pins per register; SET at +4, CLR at +8).

What the spike does now (`usbc_sink()` and `charger_setup()` in cappu-helper.c, run by
init): clear `DISABLE_RD_RP`, select UFP with the `DISABLE_TERM` sequence, wait for
"attached as sink", then set the charger from the current the port advertises on CC
(3 A port: 2 A input limit, 2.048 A charge current; 1.5 A port: 1.5 A / 1.536 A). The
bq24297 alone only knows USB 2.0 detection and stays at 500 mA on a host. Measured on
the PC's USB-C port: +1.39 A into the battery with the spike running, against +0.39 A
in LineageOS with the screen off. A small guard process stops charging outside 0-45 C
by the gauge, since nothing else here watches battery temperature.

vgp4 (1.8 V) and vgp6 (3.3 V), the touch supplies, are also always-on now; with them
off the touch bus (i2c0) timed out, with them on address 0x38 NACKs (the controller is
still held in reset: next step with the display work).

For a real driver later: mainline `extcon-usbc-tusb320` has no handling of register
0x45 and no sink preference; it needs both for this board.


## Display on mainline DRM: dual-link DSI works (2026-11-22)

mediatek-drm now drives the panel itself: 1536x2048 at 60.33 Hz (stock: 16.52 ms per
frame by SurfaceFlinger's own measurement), both DSI links frame-locked to within 1 us,
a full frame through the split every frame, and the panel answering DCS reads (power
mode `0x9c`, the value the vendor's ESD check expects; DSI error count 0). fbcon runs on
it; simplefb is only the console until the DRM device binds.

Path, described as an OF graph in the DTS so that mediatek-drm builds it instead of its
fixed MT8173 path:

    OVL0 -> COLOR0 -> AAL -> OD -> RDMA0 -> UFOE (left/right mode) -> SPLIT1 -> DSI0 + DSI1

Kernel changes (in the kernel branch since):

- `mtk-mmsys`: `DDP_COMPONENT_SPLIT0/1`, MT8173 routes UFOE -> SPLIT1 -> DSI0/DSI1.
- `mtk_ddp_comp`: a SPLIT component (clock, enable); UFOE left/right mode when the
  UFOE node has `mediatek,ufoe-lr-mode` (START | LR_EN, frame size).
- `mtk_dsi`: dual link. DSI0 owns DSI1 through `mediatek,dual-dsi-slave` (DSI1's node
  stays disabled; registers, clocks and PHY are taken from it). Each link gets half of
  every line at half the pixel clock; commands go down both links; video is started
  with `DSI_DUAL_EN` on both and the start bit on the first controller only.
- `panel-novatek-nt35523`: the vendor init and sleep sequences, supplies, two reset
  lines, optional backlight; `dsi_status` in sysfs reads the panel's status registers.
- Both property names are bring-up names, not upstream bindings.

What was wrong on the way, in the order it was found. Each of these is a real fault in
mainline's handling of a display that the bootloader leaves running (or of an MT8173
DSI panel that takes DCS commands, which no upstream MT8173 board has):

1. **OVL interrupt before there is a CRTC state.** LK leaves `OVL_INTEN` set; the first
   frame-done interrupt after the vblank callback is registered dereferences a NULL
   state in `mtk_crtc_ddp_config()`. The OVL driver now masks and clears its interrupts
   before requesting the IRQ.
2. **Endless loop in the DSI interrupt handler.** It acknowledges until the engine is
   not busy; in video mode that is never. Bounded now.
3. **DSI interrupt requested after the host is registered.** Registering the host
   probes the panel; if every other component is ready, that binds the DRM device and
   runs the first modeset, panel commands included, inside `mipi_dsi_host_register()`,
   before `devm_request_irq()`. Every command then times out after 2 s although the
   hardware finished it. The IRQ is now requested first.
4. **The inherited video stream must be stopped properly.** Clearing the start bit or
   resetting the engine under LK's running stream parks the video state machine
   mid-frame, and neither the engine reset nor the block reset clears that. Symptoms:
   the first command never starts (busy, command state idle), and the two links resume
   from different lines. Then pixels only flow while both links are in their active
   region, the overlay cannot finish its frame before the next start-of-frame, and
   every other frame is dropped: 30 Hz, visible flicker, `BUF_UNDERRUN` in `DSI_STA`,
   RDMA "abnormal EOF". The driver now stops such a stream at bind time the way a
   stream is always stopped: command mode on both links, wait until both are idle,
   then drop the pairing and the start bits.
5. **Wake-up from ULPS needs the request held.** Mainline pulses `WAKEUP_EN` with no
   delay; on this controller lanes that really are in ULPS then stay there and an LP
   command hangs. Now held for 1.5 ms. (Not what bit us at boot, but reproduced by
   hand and needed after a real power-off.)

Timing. In burst mode the link, not the pixel clock, sets the frame time. The panel
mode is chosen so that mainline's formulas give the vendor's lane rate (790 Mbit/s) and
line time: 263.333 MHz, htotal 2110 for the whole panel, i.e. per link 768 active
pixels in a 1055-pixel line at 131.67 MHz. Result 16575.7 us per frame.

Tools for checking a display nobody is looking at (all in `cappu-helper`, run from the
spike shell):

| Command | What it shows |
|---|---|
| `vblank [N]` | real refresh rate from N DRM vblanks |
| `disptrace [ms]` | DSI0 frame period, DSI1's frame phase against it, pixels through the split per frame, OVL and RDMA status per frame |
| `dispcurve [ms [step [edges]]]` | where OVL, OD and the split are, sampled through a frame |
| `dsirestart FLAGS DELAY` | stop and restart the two links with a chosen sequence |
| `pattern [fb]` | test picture: blue left half, green right half, white frame, diagonal |
| `cat /sys/bus/mipi-dsi/devices/1401b000.dsi.0/dsi_status` | panel power mode, pixel format, signal mode, self-diagnostic, DSI error count |

Register references: [captures/lk-display-registers.txt](captures/lk-display-registers.txt)
(LK at handover), [captures/los-display-registers.txt](captures/los-display-registers.txt)
(stock kernel with the screen on; note that it runs a different path, RDMA0 from memory,
with OVL decoupled).

Panel power and backlight (verified 2026-11-22): the DTS describes the 1.8 V enable
(GPIO71), the TPS65132 bias rails (i2c2 0x3e, enables GPIO8/GPIO13), both reset lines
(GPIO127 and PMIC GPIO14) and the LP8556 backlight (i2c2 0x2c, enable GPIO103). Three
blank/unblank cycles through `/sys/class/graphics/fb0/blank`: every rail and the reset
go low, and on the way back the panel initialises (power mode `0x9c`), the links are in
step and the rate is 60.33 Hz again.

The kernel side is on GitHub: `github.com/t-chamb/linux`, branch `cappu-mainline`
(16 commits on v7.4-rc3; `make ARCH=arm64 defconfig cappu_spike.config`). The branch
holds what has been verified on the tablet; the working tree is ahead of it.

Still open:

- The touchscreen driver probes ("generic ft5x06 (01)") with VGP6/VGP4 as supplies;
  events not checked yet.
- OD and AAL are left as mainline configures them (dither on, AAL enabled). CMDQ was unused
  until 2026-11-24, see "A compositor waiting for ever".

### Test loop without fastboot downloads

LK's fastboot hung for good in the middle of a download on 2026-11-22 (1 transfer in
about 27; the same bug as with large images during the LineageOS work). Nothing on the
host can restart it then, only a 15 s hold of the Power key. `spike-loop.sh` therefore
no longer sends the image through fastboot: a running spike takes it over its serial
shell (`@recv`, CRC-32 checked on receipt and on read-back) and writes the recovery
partition itself; from LineageOS it is pushed over adb and written with `dd`, then
verified by SHA-256. fastboot is only used for commands (`oem reboot-recovery`,
`reboot`). `tools/fastboot-unstick.py` confirms a hang: it tries to feed the stalled
download and reports that the bootloader is not reading.

## Display behind the IOMMU, and Vulkan on the panel (2026-11-22)

Presenting GPU buffers needs the display behind the M4U: the Vulkan swapchain's buffers
are not contiguous. Three things stood in the way.

1. **Every larb has to be enabled.** With only larb0 the IOMMU driver refuses to
   register (-EINVAL): each node with an `iommus` property needs its larb. The DTS now
   enables the IOMMU, SMI common and all six larbs.

2. **The overlay is still reading LK's framebuffer when the IOMMU comes up, and the
   drivers stop its clocks under it.** LK hands over with OVL0 scanning out
   0xfcf00000. Two separate things go wrong.

   *Translation faults.* As soon as the larb turns translation on for that port the
   reads fault (`fault type=0x5 iova=0xfd... larb=0 port=0`). The fix is the one the
   device tree binding has for this case, and what the vendor kernel does with a fixed
   MVA: keep the bootloader's framebuffer mapped 1:1 for the overlay.

       lk_framebuffer: lk-framebuffer@fcf00000 {
               reg = <0 0xfcf00000 0 0x2b00000>;
               no-map;
               iommu-addresses = <&ovl0 0 0xfcf00000 0 0x2b00000>;
       };
       &ovl0 { memory-region = <&lk_framebuffer>; };

   mtk_iommu did not look at such regions at all, and needed three changes:

   - `mtk_iommu_get_resv_regions()` calls `iommu_dma_get_resv_regions()`.
   - A domain has no page table until its first device is attached, and the core
     creates the direct mappings before that. `mtk_iommu_iova_to_phys()` dereferenced
     the missing table (NULL pointer at 0.49 s, the first attempt); it now returns 0,
     and `mtk_iommu_map()` returns -ENODEV, on which the core tries again after the
     attach. It says so once: "IOMMU driver was not able to establish FW requested
     direct mapping". Harmless here, since the larb applies the port's translation
     enable only when it is next resumed.
   - All multimedia devices of an MT8173 share one domain, and
     `iommu_dma_init_domain()` keeps only the regions of the first device out of the
     IOVA allocator. The overlay is not the first, so the allocator handed out
     0xfe000000 for the new framebuffer, inside the mapped range: `__arm_v7s_map`
     warned and fbdev setup failed with -ENOMEM. The DMA layer now reserves the regions
     of every device that joins an initialised domain.

   *Clocks stopped under a running overlay.* With the faults gone the first modeset
   still hung on most boots: "vblank wait timed out", then the fbcon takeover stalls
   and the hung-task detector reboots. A soak of the image with only the mapping:
   0 good boots of 6 (8 of 9 hung counting earlier ones; the single good boot had been
   taken for a fix). A tracer in the bring-up file (`cappu_ovl_state()`: is OVL0's
   position counter moving, what does its SMI request line say) showed the moment:

       iommu suspend, before:    ALIVE  rdma0 10000001 (greq 0)  INFRA_PDN 000000c0
       iommu suspend, clock off: still  rdma0 90000001 (greq 1)  INFRA_PDN 000001c0
       the overlay stands still after probe of ...
       iommu resume, done:       ALIVE  ...

   Runtime PM treats the IOMMU as idle once it has attached its devices and gates
   `infra_m4u`. Every multimedia master reaches memory through the M4U, translated or
   not, so the overlay's next request is simply not granted any more. It usually
   resumes when the clock returns; when it does not, the overlay sits in "processing"
   for good, the soft reset of the takeover never finishes (flow control state
   `s_w_rst`), and no frame ever completes. The larb's clock is stopped the same way:
   the driver core resumes a device's suppliers only for the duration of its probe,
   so after the overlay's probe the larb is suspended under it (MMSYS CG0 bit 1 set
   while DSI is still in video mode).

   Two changes, each keeping a block powered for as long as the bootloader's use of
   it lasts:

   - mtk_iommu takes a runtime PM reference at probe and drops it in `sync_state()`,
     that is when all of its consumers have been probed. (With consumers that have
     no driver that never happens and the M4U clock stays on; `fw_devlink.sync_state=
     timeout` would bound it.)
   - mtk_disp_ovl checks at probe whether the overlay is enabled, and if so holds
     its own runtime PM reference (and with it larb0, SMI common and the IOMMU) until
     the first `clk_enable`, where it stops the engine as the vendor driver does:
     engine and layers off, reset, wait for the idle or wait-for-SOF state.

   Soak results (boots with a working display / boots):

   | Image | Good |
   |-------|------|
   | identity mapping only | 0 / 6 |
   | plus the overlay holding larb0 | 3 / 7 |
   | plus the IOMMU held until sync_state | 13 / 13 |

   `tools/spike-soak.sh N` boots the image in the recovery partition N times and
   records each result; it only sends fastboot commands.

   Result: no IOMMU fault at all (interrupt count 0), the overlay alive right up to
   the DSI stop and in wait-for-SOF at the takeover,
   `/sys/kernel/iommu_groups/0/reserved_regions` shows
   `0xfcf00000 0xff9fffff direct`, framebuffers at 0xfc000000 and below, 60.33 Hz,
   blank and unblank fine.

   What this still depends on: the overlay is the first user of larb0 to be probed
   (device tree order). A larb0 user probed before it would let the larb's clock stop
   once, before the overlay holds it.

3. A panel status read with the screen blanked ran into the powered-down host (seven
   500 ms timeouts). `dsi_status` now reports `off` in that state.

Vulkan on the panel: `userspace/tests/vk_disp.c` takes the display with
VK_KHR_display, creates a FIFO swapchain (three 1536x2048 XRGB images) and draws the
triangle of `vk_tri` in a moving viewport.

    display "?": 1536x2048 px, 406x542 mm      (Mesa makes the size up from 96 dpi)
    mode: 1536x2048 at 60.233 Hz
    swapchain: 3 images, 1536x2048, format 44
    PASS 300 frames, 60.33 frames per second, longest frame 16.9 ms

During a run plane 0 scans out a buffer allocated by `vk_disp` (through the IOMMU at
0xfb000000), RDMA0 reports no underrun, and the process uses about 10 % of one core, so
no frame is copied by the CPU. Runs before and after a blank/unblank cycle both pass.

These kernel changes (mtk_iommu, dma-iommu, mtk_disp_ovl, the `off` state of
`dsi_status`, 8 bits per colour in the panel driver) and the DTS changes are in the
working tree only, not yet in the kernel branch.

Still open: touch events (the driver probes and the interrupt is registered, nobody has
touched the screen while it ran), Bluetooth, audio and cpuidle.

## OpenGL ES through zink, glmark2, Wi-Fi scan (2026-11-22)

The PowerVR driver in Mesa is Vulkan only, so GLES has to come from zink on top of it.
That is what an Android build would use as well (or ANGLE, on the same Vulkan driver).

The GL stack does not fit in the boot image (libgallium needs LLVM: 229 MB unpacked).
`userspace/mk-payload.py` packs it as a plain tar without the files the boot image
already holds, `spike-shell.py --upload` sends it to `/tmp` over the serial shell
(8.5 s), and `tar xf /tmp/gl.tar -C /` unpacks it over the RAM disk root.

- **Thread stacks.** Everything crashed with SIGSEGV right after the first GL calls.
  musl gives new threads 128 KiB unless the program's PT_GNU_STACK header says
  otherwise, and Mesa overflows that in a worker thread with zink on this driver. Link
  with `-Wl,-z,stack-size=8388608`, or patch a packaged binary with
  `userspace/set-stack-size.py`.
- **`userspace/tests/gles_tri.c`**: EGL on the surfaceless platform or on a GBM device,
  a 256x256 framebuffer object, one triangle, five pixels read back and compared.
  Passes exactly on surfaceless, on `/dev/dri/card1` (mediatek-drm) and on the render
  node. Mesa picks zink by itself in all three cases; no driver override is needed.

      GL_RENDERER zink Vulkan 1.2(PowerVR Rogue GX6250 (IMAGINATION_OPEN_SOURCE_MESA))
      GL_VERSION  OpenGL ES 2.0 Mesa 26.1.6

  ES 3 contexts are refused (EGL_BAD_MATCH).
- **kmscube** (Alpine package, stack size patched) on the panel through GBM and KMS
  page flips: 600 frames at 60.33 per second. It takes a readable stdin as "user
  interrupted", so give it one that stays quiet (`sleep 14 | kmscube -D /dev/dri/card1`).
- **glmark2-es2-drm** 2023.01 (Alpine edge package), fullscreen at 1536x2048: all 33
  scenes run, score **59**. Full table in
  [captures/glmark2-zink-gx6250.txt](captures/glmark2-zink-gx6250.txt). Simple scenes run
  at 60 to 155 fps; the ones that render to textures at full size or have heavy
  fragment shaders are slow (effect2d 4 to 12, terrain 2, shadow and refract 6). No
  GPU error or reset in the kernel log; battery temperature rose from 26.5 to 30.3 C.
- The Vulkan driver reports what a compositor stack needs for buffer sharing:
  `VK_EXT_external_memory_dma_buf`, `VK_EXT_image_drm_format_modifier`,
  `VK_KHR_external_fence_fd` and `_semaphore_fd`, `VK_KHR_sampler_ycbcr_conversion`,
  `VK_KHR_timeline_semaphore`, `VK_KHR_swapchain` (92 extensions in all).

Wi-Fi: `iw dev wlan0 scan` returns 23 networks on 2.4 GHz and 5 GHz, the strongest at
-44 dBm. The interface comes up with Broadcom's default MAC address (the tablet's own
is not in the NVRAM file used here), and without `regulatory.db` in the boot image the
regulatory domain stays at the world default.

With this the goals of the spike are met: mainline boots on all cores from the stock
bootloader, the display, charger, eMMC, Wi-Fi radio and GPU work, and Vulkan and GLES
both draw to the panel.

## CPU frequency scaling and thermal (2026-11-22)

LK hands over with the A53s at 1105 MHz and the A72s at 851.5 MHz, and until now they
stayed there. `CONFIG_ARM_MEDIATEK_CPUFREQ=y` with the OPP tables of mt8173.dtsi:

| | A53 (cpu0,1,4,5) | A72 (cpu2,3) |
|---|---|---|
| Frequencies | 507 to 1703 MHz, 8 steps | 507 to 2106 MHz, 8 steps |
| Supply | MT6397 VCA15 (`vpca15`) | DA9212 buck A, SRAM on `vsramca7` 100 mV above |
| At the top step | 1.125 V | 1.130 V, SRAM 1.150 V |
| sha256 of 24 MB, bottom / top step | 2.19 s / 0.66 s | 1.14 s / 0.29 s |

The tables were checked against the vendor's (`mt_cpufreq.c`): the A72 table is the
vendor's 2.1 GHz speed-bin table, the A53 table has the vendor's frequencies with 12 to
65 mV more. The supplies are the ones the vendor driver names (VPROC_CA53 is the
MT6397's VCA15 buck, the A72s are on the DA9212 with VSRAM_CA57 tracking).

Thermal: `mtk-thermal` (thermal controller behind the AUXADC, calibrated from the
efuse) gives a `cpu-thermal` zone with the trips of mt8173.dtsi (68 and 85 C passive,
115 C critical) and the two cpufreq cooling devices. All six cores hashing for 100 s:

| Governor | Temperature | Throttling |
|---|---|---|
| step_wise (default) | 78 C after 2 s, 96 C and rising at 90 s | never past step 2 of 7 |
| power_allocator | flat at 74 C | A72s held at 1.0 GHz, A53s at full speed |

step_wise takes a step back whenever a reading is lower than the one before, so it
never gets hold of a load like this. The config fragment makes power_allocator the
default. Hashes computed during and after the runs are correct.

Not done: CPU idle states (needs PSCI CPU_SUSPEND through the stock BL31, untested),
SVS, and the MT8176's own compatible in the device tree.

## A kernel configuration for Android (2026-11-22)

- **Binder is Rust only.** `drivers/android/` in 7.4 has no C driver left:
  `CONFIG_ANDROID_BINDER_IPC_RUST` (with binderfs built in) depends on `CONFIG_RUST`.
  The build host needs rustc (1.85 or later; 1.100 here), `rust-src`, libclang and
  `bindgen` (0.71.1 or later; `cargo install bindgen-cli` gave 0.73.2).
  `make ARCH=arm64 rustavailable` says what is missing. The kernel itself is still
  built with GCC.
- **Size.** LK refuses a kernel that unpacks to more than 0x1c00000 bytes, and the
  defconfig kernel with the bring-up options was at 27.77 MB. `cappu-trim.config`
  switches off 172 options (other MediaTek SoCs' pin controllers and clocks, PCI,
  SCSI/ATA/MTD, Ethernet, the USB controllers of other SoCs, KVM, SVE/SME, kexec,
  KALLSYMS_ALL, ...). With the Android options added the Image is 22.48 MB.
- **Android options.** `cappu-android.config` takes the base fragment of AOSP's
  `kernel/configs` (android-6.12; the 6.18 files of the android-17.0.0_r1 tree are
  empty) less what mainline does not have (ASHMEM, DM_DEFAULT_KEY, CPU_FREQ_TIMES,
  UID_SYS_STATS, XT_MATCH_QUOTA2). netd's legacy iptables interface now sits behind
  `NETFILTER_XTABLES_LEGACY`. /dev/mem stays on while bring-up needs it.

`tools/build-cappu.sh` merges the three fragments in that order. The result boots in
the spike: binderfs mounts with `binder`, `hwbinder` and `vndbinder`; f2fs, fuse,
overlayfs, zram and the system and CMA dma-heaps are there; display, Vulkan, Wi-Fi,
charger, cpufreq and thermal as before; 8 good boots of 8 in the soak.

## Android userspace: first steps (2026-11-22)

Target: LineageOS 24 (android-17.0.0_r1) from `/mnt/aosp/lineage-24.0`, with a new
device tree `device/xiaomi/cappu_ml` (copy in `android/device-xiaomi-cappu_ml`),
modelled on AOSP's `device/linaro/dragonboard`, the reference device for Android on a
mainline kernel. First product: `cappu_ml_mini`, the "mini" Android of that tree (no
zygote, no framework: init, service managers, logd, adbd, vold, a shell), to get the
boot path right before anything with a screen.

Build system, as found:

- **Siso.** Android 17 runs Siso in place of ninja, and Siso takes its configuration
  directory relative to the source tree: with `OUT_DIR` outside the tree it fails with
  "failed to load @config//main.star". The output is on the SSD pool behind a symlink
  `out` instead.
- **Products that are not `lineage_*`** need two things that LineageOS's own products
  get from `vendor/lineage`: `PRODUCT_SOURCE_ROOT_DIRS += -prebuilts/misc/protobuf_vendorcompat`
  (else a duplicate module with `hardware/lineage/compat`), and `LINEAGE_BUILD` in the
  environment after `lunch` (else `vendor/lineage/build/soong` misses its variables:
  "unknown variable $(KERNEL_BUILD_OUT_PREFIX)").
- `init.usb.rc`, `init.usb.configfs.rc` and `hosts` are modules now; the
  `PRODUCT_COPY_FILES` lines of the old minimal product lists collide with them.
- `tools/los24-build.sh` runs the build niced inside a systemd scope with a memory
  limit: the build host runs other services.
- With `LINEAGE_BUILD` set, a product that has the framework must be a LineageOS
  product: the dexpreopt check wants `org.lineageos.platform` among the system server
  jars. So the full product is `lineage_cappu_ml` and inherits
  `vendor/lineage/config/common_full_tablet_wifionly.mk`; only the mini product stays
  plain AOSP.

State on 2026-11-22, 23:10: `cappu_ml_mini` builds (40 minutes, 54,000 steps; system
153 MB sparse, vendor 2 MB, ramdisk 1.6 MB; kept in
`/ssd/projects/aosp-out/cappu_ml-mini-images`) and `spike/boot-android.img` (a local file,
not in this repository) is packed from it. It has not run on the tablet yet. `lineage_cappu_ml` (software rendering:
ANGLE on SwiftShader, minigbm with its generic dumb-buffer backend, drm_hwcomposer,
the generic software HALs of hardware/interfaces) passed configuration and is building
(160,000 steps).

Boot path for bring-up, chosen so that nothing is written to the tablet's eMMC apart
from the recovery partition the spike already uses:

    LK -> kernel + ramdisk (recovery partition, Android boot image v0)
       -> /init = cappu-helper: USB gadget ACM + NCM, 10.77.0.2 on usb0,
          /dev/nbd0..2 = system, vendor, userdata served by the host (qemu-nbd)
       -> exec /init.real = Android's first-stage init, fstab.cappu on /dev/block/nbd*
       -> adb over TCP on the same link; the helper's serial shell stays, in a child
          that enters init's root for each command

- `tools/mkandroid-bootimg.sh` puts the helper in front of Android's ramdisk;
  `tools/android-host.sh` exports the images, bound to the link's own address, and
  configures the host side of the link when it appears.
- The kernel command line (built in, LK passes only 99 characters) now carries
  `androidboot.hardware=cappu androidboot.selinux=permissive`.
- The helper's NBD negotiation (fixed newstyle, default export) is tested against
  qemu-nbd on the host.

Mesa for Android: the tree's `external/mesa3d` (26.1.0-devel) is generated for
gfxstream only. Upstream 26.1.6, the release tested in the spike, configures against
NDK r26 with `-Dplatforms=android -Dandroid-stub=true`, but the PowerVR driver compiles
an OpenCL C library at build time: a cross build needs `mesa_clc` and `vtn_bindgen2`
built for the host first (libclang, SPIRV-LLVM-Translator, libclc), then
`-Dmesa-clc=system`. Not done yet. The UI can come up before that on ANGLE over
SwiftShader, as the DragonBoard tree's software-rendering product does.

## First Android boots (2026-11-22 23:20 to 2026-11-23 00:30)

The minimal product, eleven boot attempts, each ending at the next missing piece. The
console of each attempt comes back through LineageOS's pstore (`pull-crashlog.sh`).

| # | How far | What was missing | Fix |
|---|---------|------------------|-----|
| 1 | helper: gadget, usb0, three NBD devices attached in 2.7 s; Android's first-stage init starts | `mount selinuxfs: Invalid argument` | SELinux was not among the active LSMs: `CONFIG_LSM="...,selinux,bpf"` (the defconfig's string does not name it) |
| 2 | init mounts /system from nbd0, switches root | "Unable to move mount at '/helper-proc'" | the helper's private proc mount must not exist during the switch; it is made 15 s later, in the old root |
| 3 | /vendor mounted, policy loaded, second stage, rc files parsed | `cgroup: Unknown subsys name 'cpuset'`, no process group, no service | `CONFIG_CPUSETS_V1=y` (and `MEMCG_V1`): Android mounts cpuset as a v1 hierarchy |
| 4 | ueventd and apexd-bootstrap run, APEXes mounted, then stuck in `wait_for_coldboot_done` | every property set refused, "SELinux permission check failed", in a permissive system | see "PID 1 and nullfs" below |
| 5-7, 10 | logd, servicemanager, vold, keystore2 start | "Using /dev/binder failed: unable to mmap transaction memory" in all of them | see "bindgen and the empty aligned struct" below |
| 8, 9 | helper stuck attaching the block devices | qemu-nbd had reached its client limit: a tablet that resets leaves its connections half-open | `android-host.sh` starts fresh servers for every boot; the helper's negotiation has timeouts |
| 11 | binder works; vold talks to servicemanager, /data (blank image) is formatted with mke2fs over NBD | keystore2 aborts (the minimal product has no KeyMint HAL), vold waits for it, init gives up after 20 s | product content, not kernel: the LineageOS product has the HALs |

Also on the way: the helper's dead-man timer has to be stood down at the handover (it
restarted two boots after 120 s), and `adb root` restarts adbd a few seconds after it
returns, so a push right behind it fails (`boot-recovery-image.sh` waits for uid 0).

**PID 1 and nullfs.** fs/fs_struct.c in 7.4 has `validate_fs_switch()`: when PID 1
stops sharing its fs_struct ("VFS: Pid 1 stopped sharing filesystem state"), the old
one gets nullfs as its root, on the grounds that no sane init does this. Android's
init does: it starts the property service thread and then calls
`unshare(CLONE_NEWNS)` from the main thread. The property thread stays on the old
fs_struct, and from then on cannot open anything:

    140   openat(AT_FDCWD, "/sys/fs/selinux/access", O_RDWR|O_CLOEXEC) = -1 ENOENT

(strace on init, from the helper's shell). libselinux reports that as a denial, so
every `setprop` fails, ueventd cannot set `ro.cold_boot_done`, and init waits for it
for ever. The kernel itself says the policy allows the set (written to
`/sys/fs/selinux/access` by hand: `1 ffffffff 0 ffffffff 1 0`). The working tree keeps
the old behaviour for kernels built with the binder driver (a bring-up patch, not for
upstream as it stands; this will hit every Android on 7.4).

**bindgen and the empty aligned struct.** Without `CONFIG_SCHEDSTATS`,
`struct sched_statistics` is `{} ____cacheline_aligned`. bindgen emits it as a plain
empty struct, without the alignment, so in the Rust view every member of `task_struct`
after `stats` is 24 bytes early (C: `mm` at 1136, `pid` at 1264; Rust: 1112 and
1240). The Rust binder driver reads `current->mm`, `->group_leader` and `->pid`
through those offsets, takes the mapping for another process's and returns EINVAL
from every mmap. Found by printing both sides' offsets from the built image
(`x/40dw &cappu_layout_c` and `&CAPPU_LAYOUT_RUST` in gdb on vmlinux; they agree up to
`uclamp_req` and differ from `stats` on). `CONFIG_SCHEDSTATS=y` makes the struct
non-empty, and all 40 compared members agree. Worth a report upstream: any Rust code
that touches a task is affected on such a config, whatever the compiler.

## LineageOS 24 with the framework (2026-11-23, from 01:20)

`lineage_cappu_ml` (software rendering) built: system 1.8 GB sparse, vendor 142 MB.
Same boot path, the images of the full product served instead of the mini one.

| # | How far | What was missing | Fix |
|---|---------|------------------|-----|
| 1 | init through `post-fs-data` and `zygote-start`, then every process in D state (`__wait_on_buffer`), host cannot ping the tablet | netd, on start, deletes all routing policy rules except those at priority 0 and ends its own list with "from all unreachable": the main table, where usb0's connected route lives, is never looked at again, and the block devices under /system stop | the helper adds `0: from all to 10.77.0.0/24 lookup main` by netlink before the handover (`rule_subnet_to_main()`); netd keeps priority 0 |
| 2 | 77 s to surfaceflinger, the composer HAL and the boot animation; zygote restarts every 11 s | three separate things, below | |

What attempt 2 showed, all read from one logcat pulled over the link
(`logcat -d | nc 10.77.0.1 9999`, with `nc -l` on the host):

- **ashmem.** system_server dies in `ApplicationSharedMemory.create`: "Failed to
  create ashmem: No such file or directory". Mainline dropped ashmem in 5.18.
  libcutils of Android 17 moves to memfd by itself only with the `memfd_class`
  SELinux capability, vendor API level 202604 and target SDK 37; otherwise it wants
  `sys.use_memfd=true`. Set as a vendor property (`use_memfd_prop` is settable by
  vendor_init). Set by hand on the running system, system_server got through
  WindowManager, InputManager and Bluetooth before the next stop.
- **/metadata.** That stop: "Invalid feature flag:
  android.security.aapm_feature_disable_insecure_wifi_autojoin" from
  AdvancedProtectionService. No flag lookup works, because aconfigd failed in
  early-init: "failed to copy file from /system/etc/aconfig/package.map to
  /metadata/aconfig/maps/system.package.new". Android 17 needs a metadata partition,
  mounted in the first stage. Added: `BOARD_USES_METADATA_PARTITION`, a fourth block
  device (`nbd3`, a 64 MiB ext4 image that `android-host.sh` formats, since the first
  stage has no mkfs), fstab and file_contexts entries.
- **userfaultfd.** "Error reading named image component header for
  /system/framework/boot.art, error: ValidateOatFile found read barrier state mismatch
  (oat file: false, runtime: true)", then a dex2oat run in every zygote. The boot image
  is compiled for ART's userfaultfd collector; without `CONFIG_USERFAULTFD` the
  runtime falls back to the read-barrier collector and rejects it.
  android-base.config does not ask for the option; the GKI kernels have it. Compared
  the GKI 6.18 configuration (from the prebuilt's IKCONFIG) against this kernel and
  took what userspace relies on: `USERFAULTFD`, `ANON_VMA_NAME`, `LRU_GEN`, a few
  netfilter matches and qdiscs for netd (in `cappu-android.config`). Image 22.76 MB.
- **DRM master.** The boot animation was being drawn, but on a 1024x768 display:
  drm_hwcomposer's headless fallback (screenshot through `screencap`). In
  `/sys/kernel/debug/dri/1/clients` the master of the display controller's card node
  is the gralloc allocator service. minigbm has no backend for the GPU's render node,
  falls through to the card nodes, and the first opener of a card node that has no
  master becomes its master and keeps it; the composer, started 7 PIDs later, is
  refused. Patched `external/minigbm` (`cros_gralloc_driver.cc`): drop master right
  after the open. The reference devices never see this because their GPU and display
  are one DRM device with a render node.
- **adb.** LineageOS makes userdebug builds non-debuggable and adb authenticated
  (`ro.adb.secure=1`, `persist.sys.usb.config=none`), so init.usb.rc stops adbd the
  moment it starts. `WITH_ADB_INSECURE := true` in the product, for as long as there
  is no way to answer the authorisation dialog.
- First boot only: apexd took 125 s, unpacking 27 compressed APEXes to /data over the
  link. `PRODUCT_COMPRESSED_APEX := false`.
- The helper now lowers the console loglevel to 5 at the handover: in permissive mode
  every denial is a kernel log line, drawn on the framebuffer console and sent down
  the serial gadget in between the shell's replies.

**Attempt 3 (02:00), with all of the above: the panel shows LineageOS.** 51 s after
the kernel starts, zygote, surfaceflinger and system_server are up; the composer is
DRM master (`clients`: allocator `n`, composer `y`), plane 0 carries an AB24
1536x2048 framebuffer "allocated by" the composer, `wm size` says 1536x2048, and a
screenshot shows the boot animation at panel resolution. `adb connect 10.77.0.2:5555`
works (root after `setprop service.adb.root 1; setprop ctl.restart adbd` from the
serial shell: LineageOS gates `adb root` behind a developer setting). The kernel sees
all the hardware it saw in the spike: `wlan0`, the ft5x06 touch controller, three
key devices, battery gauge and charger, thermal zones, both cpufreq policies; zram
swap is on. Two more stops:

- **Audio policy.** system_server sat in `StartAudioService` until its watchdog:
  audioserver was waiting for `android.hardware.audio.core.IModule/default`. The
  generic HAL registers exactly the modules that `audio_policy_configuration.xml`
  names, and there was no such file; audioserver opens every module instance the
  HAL's APEX declares (default, r_submix, bluetooth) and waits for ever for one that
  is missing. The device tree now ships a policy that names those three (primary and
  r_submix from frameworks/av, `bluetooth_with_le_audio_policy_configuration_7_0.xml`),
  the set Cuttlefish uses with the same HAL. Tried first on the running system with an
  overlayfs over /vendor/etc: boot animation ends, SystemUI and Launcher3 start.
  (Two traps in that test: files copied into an overlay's upper directory behind its
  back are not seen, and servicemanager restarts a stopped HAL by itself as soon as a
  client asks for its interface, before the new files are in place.)
- **Tracepoints for BPF.** Half a minute later system_server aborts, every time:
  `abort` in `android::bpf::BpfMapRO::abortOnMismatch`, from
  `meminfo::ReadProcessGpuUsageKb`, from `AppProfiler.reportMemUsage`. The map
  `/sys/fs/bpf/map_gpuMem_gpu_mem_total_map` does not exist: none of the platform's BPF
  programs loaded, because they are tracepoint programs and the kernel had no
  `CONFIG_BPF_EVENTS` (tracing was off to keep the image small). The framework takes
  the maps for granted. Enabled `FTRACE`, `KPROBE_EVENTS`, `UPROBE_EVENTS`,
  `BPF_EVENTS` as the GKI kernels have them.
- com.android.bluetooth aborts in a loop without an HCI HAL
  ("HidlHci: assert failed: hci_ != nullptr"): the feature is declared unavailable
  (`unavailable_features.xml`) until there is one.

Harmless so far, left alone: netd's NETLINK_NFLOG quota socket (xt_quota2 is an
Android-only module).

**Attempt 4 (02:40): a packet the tablet cannot receive.** Kernel with tracing, vendor
image with the audio policy. 75 s in, every process that touches /system is in D
state again, but this time the tablet answers ping. The host's TCP connection for
nbd0 has 1.4 MB unacknowledged, RTO at its 120 s maximum, and retransmits one segment
(sequence 3919355341, 1448 bytes) over and over; the tablet never acknowledges it.
The gadget's log has, at every retransmission:

    configfs-gadget.cappu gadget.0: Bad block length: 0X6A4
    configfs-gadget.cappu gadget.0: Wrong NTH SIGN, skblen 236        (0.9 s later)
    HEAD: cc cc cc cc 39 29 9a e5 3d ba fe ea cc cc cc cc cc cc cc cc ...
    configfs-gadget.cappu gadget.0: Wrong NTH SIGN, skblen 164
    HEAD: cc cc cc cc 79 29 9a e5 bd b9 fe ea cc cc cc cc cc cc cc cc ...

0x6A4 = 1700 bytes is the NTB of one lone full-size frame as the host's cdc_ncm packs
it (the frame starts at offset 186), sent as three 512-byte packets and one of 164.
The gadget gets it in pieces: 1024 bytes that only complete, as a request, when the
next transfer arrives (adb's keepalive a second later, hence a length like 1276 and
the "bad block length"), then the rest of the third packet and the 164-byte tail.

The bytes of the two dumps occur once in the system image, which gives the segment:
`system.img.raw` at 1450424088, 1448 bytes, **three quarters of them 0xCC** (a table of
ARM branch stubs, 8 bytes of code and 24 of 0xCC padding per entry). Replayed as a
lone UDP datagram with the payload at the same frame offset
(`tools/ncm-replay.py IMG 1450424088 1448`), it fails every time, in Android and in the
bare spike; the 1448 bytes before it pass every time; `ping -s 1472` (same NTB size)
passes; random bursts of the same sizes pass. So it is the content: on the wire 0xCC
is a one-bit pulse every four bit times, the worst case for inter-symbol
interference, and a long run of it is more than this link's receive side manages. The
third 512-byte packet of the transfer never gets through, in any number of retries,
and TCP retransmits the same bytes for ever.

- Not understood yet: which end is marginal (cable, host port, the tablet's
  receiver). The squelch threshold of the T-PHY (`USBPHYACR6[3:0]`, 2 as mainline
  sets it) makes no difference from 0 to 9. LK's fastboot downloads that "hang for
  good in the middle of a transfer" and the adb pushes that failed under LineageOS 19.1
  may well be the same thing: three different software stacks on the tablet, one
  cable and one host port.
- Milder form, seen in every boot: under load an NTB now and then arrives misframed
  ("Bad block length: 0X4000"), TCP retransmits, and nothing is lost.
- Way around it for the bring-up: **dm-crypt on top of every network block device**
  (`cappu-helper` sets up `aes-xts-plain64`, 4096-byte sectors, from a key in
  `android-boot.conf`; `tools/nbd-encrypt.py` encrypts the read-only images the same
  way, checked against the host kernel's dm-crypt). Ciphertext has no such runs, and
  it differs from sector to sector, in both directions. fstab now names
  `/dev/block/dm-0..3`.

**Fourth lockout, and the end of that kind (03:35).** Sweeping the squelch threshold
from the spike's shell, the value 15 made the high-speed receiver deaf: the host sees
the tablet chirp, and then no answer to anything. Nothing on the tablet reverts a
register, the dead-man timer had long stood down, and a port reset does not help.
Power key again. The helper now has what all four lockouts lacked, a watchdog on the
host's silence: a child process restarts the tablet (into fastboot) when no command
has arrived on the serial channel for ten minutes (`@watchdog SECONDS` changes that),
and holds the SoC's hardware watchdog so that a hung kernel is reset as well.
`android-host.sh` sends a no-op command every minute while it serves, and
`spike-shell.py` takes a lock so that the two do not talk over each other. The helper
also takes a wakelock before the handover (Android suspending would drop the link
under its own root filesystem).

**Attempt 5 (afternoon): up and stable over dm-crypt.** With every block device
encrypted the boot runs through: `sys.boot_completed=1` after 75 to 100 s, no misframed
NTB in the whole run, system_server, SystemUI, launcher and the setup wizard stay up.
Two things on the way:

- fs_mgr formats /data only when the first block of the device reads as zeros. Through
  dm-crypt a blank image reads as noise, so `android-host.sh` writes the *ciphertext*
  of 4 MiB of zeros to the start of a fresh userdata image.
- The receive problem itself got smaller as well. Its signature at the host is a bulk
  transfer that completes with status 0 but takes 0.7 to 1 s (`tools/killer-measure.py`
  reads that from usbmon). Lowering the T-PHY's termination reference
  (`USBPHYACR1[10:8]`, 4 at a cold boot) to 1 brings the same transfer down to 15 ms; the
  board file now has `mediatek,eye-term = <1>`. The PHY registers survive a warm reset,
  and the vendor kernel leaves a different value behind than a cold boot does, which
  explains why the failure rate used to depend on what had run before. Which end of
  the link is marginal is still open; another cable or host port has not been tried.

## A black panel that everything reported as on (2026-11-23)

The screenshots of the launcher were real, and the panel was dark. It had been since
2026-11-22, when the panel's reset lines and regulators went into the device tree:
from then on the driver reset and re-initialised the panel at the first modeset, the
picture went away, and nothing in the kernel or in Android could tell. DRM had the
pipeline enabled, the panel answered its power mode as 0x9c (the vendor's ESD check
value), SurfaceFlinger composed frames and `screencap` returned them. Only the backlight
was visibly lit.

Ruled out, each by a test on the tablet: LP8556 control mode, overlay alpha, the bias
voltage (TPS65132 at 5.0 V instead of the vendor's 5.6 V: real, see below, but not the
cause), overdrive in or out of the path, the IOMMU (an overlay scanning raw memory),
the OVL's input (a solid background colour), dither, a cold start (a warm reboot from
LineageOS 19.1 is dark too), and the lanes being at LP-00 instead of LP-11 when reset is
released. Without reset and supplies in the device tree the picture is there, which
narrowed it to "whatever the panel needs after a reset that LK's host gives it and
mtk_dsi does not". LK's `lcm_init`, disassembled, sends the same table as the driver.

What made it tractable was a way to ask the panel instead of a person. The driver has
a bring-up attribute, `dcs`, for single DCS writes and reads, and two registers turned
out to tell the two states apart (`tools/panel-x.sh rd`, `tools/panel-rd-android.sh`):

| | picture | black |
|---|---|---|
| page 0, register 0xB7 | 0x00 | 0x40 |
| 0x52 (brightness readout, CABC) | follows the content (0x95 black fill, 0x99 test pattern, 0xb3 launcher) | 0xf3, whatever is shown |

**Cause: the clock lanes.** mtk_dsi runs the clock lane continuously in HS unless the
panel asks for `MIPI_DSI_CLOCK_NON_CONTINUOUS`; the vendor's host gates it between
bursts. On the running panel, with video flowing:

| step | 0xB7 | 0x52 |
|---|---|---|
| clock gated (`HSTX_CKLP_EN` set on both hosts), reset pulse + init sequence | 0x00 | 0x99 |
| clock made continuous, no reset | 0x00 | 0x99 |
| reset pulse + init sequence with the continuous clock | 0x40 | 0xf3 |
| clock gated again, no reset | 0x00 | 0x99 |

A panel that comes out of reset while the clock lane free-runs never takes the video;
it needs to see the lane enter HS. One flag in the panel driver. LK's picture survived
only as long as nobody reset the panel.

**TPS65132.** With both enable inputs low the chip is in shutdown: it does not answer
on I2C, and when it wakes its two voltage registers are back at 0x0a (5.0 V). While
either enable is high they hold. The mainline regulator driver programs the voltage
once, so every panel power cycle after the first ran at 5.0 V. It now writes the
voltage again after raising an enable (`regulator: tps65132: write the voltage again
after enabling an output`). The chip
does not acknowledge straight after the edge, less so the longer it was off: a write
with no delay worked after 0.5 s of blanking in the spike and failed with -ENXIO after
5 s under Android, which took the panel down with it. The write is retried for up to
40 ms; it succeeds at the first or second try.

**60.23 Hz is 30 frames per second.** The vendor's timings make a 60.23 Hz mode.
Android's default policy allows render rates up to 60.00 Hz, and a render rate is the
refresh rate divided by a whole number, so SurfaceFlinger ran the whole UI at 30.12 Hz
("renderRate=30.12 Hz" in `dumpsys SurfaceFlinger`). The mode now has 23 lines of
vertical front porch instead of 14: 59.97 Hz at the same lane rate and line time.

## The GPU under Android (2026-11-23)

`setprop persist.vendor.cappu.gfx gpu` and a reboot switch SurfaceFlinger and HWUI from
ANGLE on SwiftShader to Mesa: zink on the PowerVR Vulkan driver, OpenGL ES 2.0
("zink Vulkan 1.2(PowerVR Rogue GX6250 (IMAGINATION_OPEN_SOURCE_MESA))"). Any other
value goes back. Two things stood between the prebuilt libraries and a first frame:

- The Vulkan driver enumerates no device for a GPU it is not conformant on unless
  `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER` is set, and in a release build it says nothing
  about it. zink then reports "failed to choose pdev" and SurfaceFlinger aborts with
  "no suitable EGLConfig found". Mesa on Android reads such options from properties as
  well: `mesa.pvr.i.want.a.broken.vulkan.driver=1`, set next to
  `mesa.loader.driver.override=zink` in `init.cappu.rc`. (The names are not cut to 31
  characters in this build, whatever the size of the buffer in `os_misc.c` suggests:
  the cut names were tried and are not read.)
- The driver offers `VK_KHR_external_semaphore_fd` only when it is built with a
  desktop window-system platform. zink imports a sync file into a semaphore for every
  dma-buf it is handed, which under Android is every buffer, and does not check for
  the extension: a call through a null pointer in
  `zink_screen_export_dmabuf_semaphore`, in SurfaceFlinger's first frame. The
  extension comes from Mesa's common runtime and works on the driver's sync objects;
  `android/mesa-pvr-android.patch` enables it (upstream since Mesa 26.2).

`userspace/tests/android/vk_enum.c` lists what the system's Vulkan loader hands out and
was enough to find the first; the second came from the tombstone.

Scrolling the setup wizard's language list with injected swipes
(`tools/android-scroll-bench.sh`, stages from `tools/android-framestats.py`), median
per frame in ms:

| | software, 60.23 Hz | software, 59.97 Hz | GPU, 60.23 Hz | GPU, 59.97 Hz |
|---|---|---|---|---|
| frame, vsync to completed | 110 to 137 | 110 to 150 | 129 to 150 | 48 to 74 |
| render thread draw + swap | 38 | 36 | | 20 to 28 |
| completed to on the display | 57 | 24 | | 24 |
| between frames | 66 | 33 to 50 | | 33 |

The GPU's own time per frame is about 22 ms, so it holds every second refresh at this
resolution; SwiftShader is bound by the CPU. Display sleep and wake, the setup wizard
from the first screen to the launcher, and two cold boots ran without a crash. zink
warns once per process that the device lacks `EXT_attachment_feedback_loop_layout`;
nothing drawn so far shows it. Software rendering is still the default: it offers OpenGL ES 3.1, the GPU path 2.0.

## "A bit sluggish": where the time went (2026-11-23 evening)

First use by hand: touch works (the FT5426 interrupts, Android's pointer follows the
finger), and the UI is slow. Measured, in the order of what it cost:

**Memory.** The built-in command line still had `mem=2G` from the first spike. With
SystemUI, the launcher and Settings up, half of a 1 GB zram was in use. The stock
kernel uses all of 0x40000000-0xfcefffff and 0x100000000-0x13fffffff, the board file
reserves what it reserves, LK has the SoC's 4 GB mode on (`INFRA_MISC` bit 13, which is
all mtk_iommu looks at), and from the running 2 GB system the upper half could be
tested over /dev/mem: nine distinct values written from 0xc0000000 to 0x13fff0000 read
back, so it is real memory and not an alias of the lower half. Without `mem=`:
MemTotal 3.97 GB, nothing swapped, USB's 32-bit DMA goes through swiotlb (64 MB, a few
dozen slots in use). Reading /system over the link runs at 29 to 32 MiB/s either way,
which is USB 2.0 and what every cold start of an app waits for; that goes away with a
system on the eMMC, not before.

**The driver's side of a render pass.** `tools/android-perf.sh` (simpleperf on a
scrolling app): 79% of the app's CPU time was in the kernel, and none of it drawing.

    RenderThread   18.6%  __pi_dcache_clean_poc_nosync      16.3%  __pi_memset_generic
    zfq0 (submit)  28.6%  _raw_spin_unlock_irq              16.9%  __pi_dcache_inval_poc_nosync
    inclusive      72%  pvr_rogue_CmdBeginRendering -> pvr_spm_scratch_buffer_get_buffer
                        -> pvr_bo_alloc -> pvr_ioctl_create_bo

zink renders with `vkCmdBeginRendering`, and the PowerVR driver has no cache behind
dynamic rendering yet (its own FIXME in `pvr_arch_cmd_buffer.c`): every render pass
builds the state a `VkFramebuffer` would have kept, and the command buffer's reset
tears it down on zink's submit thread. Four changes, `android/mesa-pvr-android.patch`:

| what was rebuilt per render pass | change | render thread, draw |
|---|---|---|
| the SPM scratch buffer: 12 MB allocated, zeroed, flushed and mapped, because the cache wanted an exact size and a window and an offscreen target alternate | a larger cached buffer serves a smaller request | 25 ms to 16 ms |
| the render target dataset (free list, four buffers, a kernel object) | datasets shared between render states of the same size, as a framebuffer's is between its renders | gone from the profile |
| the end-of-tile shader, compiled twice | kept, 48 of them, by their inputs | gone from the profile |
| nothing, but `vkQueueSubmit` waited for the previous submission to finish on the GPU | the same order as a kernel-side dependency (one merged sync that the first job of each type waits for) | swap 25 ms to 5 ms: the wait was 49% of the submit thread's time, and the render thread waited for the submit thread |

With these the kernel's share of the app's CPU time is 42%. Still there: the load-op
shader is generated for every pass (17% of the render thread), and a few buffer objects
per frame come and go.

**What the GPU does with a frame.** `tools/android-gpu-jobs.sh` traces the DRM
scheduler (`gpu_scheduler` events). Each render is three jobs, geometry, a
partial-render fragment job that finishes at once, and the fragment job, and the
fragment job's time is the frame's GPU time:

| frame | fragment jobs |
|---|---|
| Settings list scrolling, 558x2048 | 9.1 ms |
| the same page pulled past its end (overscroll stretch), 978x2048 | 6.1 ms for the layer + 43.6 ms for one quad with the stretch shader |
| the same with `ro.config.avoid_gfx_accel=true` (HWUI scales instead) | 6.2 ms + 11.0 ms |
| SurfaceFlinger composing a screenshot, three passes at 1536x2048 | 10.5, 19.2, 19.8 ms |

So ordinary scrolling fits a refresh, and what did not was an effect meant for faster
GPUs: the property is now in the vendor image. `mesa.zink.debug=rp` is set as well:
zink tracks render passes only for the tilers on its list, and without it drew a window
in two passes per frame, the second beginning with a reload of the whole surface. The
GPU's clock is what the clock tree says while it runs (MMPLL enabled, 600 MHz, checked
in the registers;
[captures/gpu-clock-registers-mainline.txt](captures/gpu-clock-registers-mainline.txt));
what the stock kernel sets has not been compared yet.

After all of it, on the list (`tools/android-scroll-bench.sh`, `SWX=280`): frame time
vsync to completed 24 to 34 ms median and 61 to 101 ms at the 90th percentile, against
32 to 42 ms and 111 to 151 ms with the driver as it was at 19:00. A thousand random
events over four apps (`monkey`) and the screenshots are clean with the changed driver.

## Standalone: LineageOS 24 from the tablet's own storage (2026-11-23 night)

No host any more. LineageOS 19.1's data partition is plain ext4 without encryption and
had 48 GiB free, so LineageOS 24 lives next to it as four files in `/data/los24`
(`system.img` and `vendor.img` as built, a 16 GiB sparse `userdata.img`, a 64 MiB
`metadata.img`), and the boot image in the recovery slot starts it from there.
LineageOS 19.1 stays the regular boot, untouched except for that directory. A raw,
verified copy of the partition was taken first
(`tools/userdata-backup.sh`: 58 GB, 2.4 GB as zstd, SHA-256 equal to the tablet's own).

- The helper has a second mode (`android-boot-local.conf`: `local PARTITION DIR` and
  one `image NAME [ro|MiB]` per device): it mounts the partition, attaches a loop
  device to each file (4096-byte blocks, direct I/O), puts a `linear` device-mapper
  target on each so that the fstab's dm-0 to dm-3 hold for both modes, and lets go of
  the mount point again, because Android's init stops at a mount it cannot move into
  its new root. The loop devices keep the file system alive. No wait for a host and
  no restart on its silence; the USB gadget is still set up for one that is plugged in.
- `tools/android-install-local.sh` copies the images from a tablet that is up on the
  mainline kernel. Three things about Android's tools on the way: `adb exec-in` runs
  its command on a pty on this adbd and stalls at the first flow-control byte (the
  images go by `adb push`); the bundled zstd fails with "Unsupported parameter" unless
  told `--single-thread`, and writes zeros out instead of holes (`cappu-helper
  digholes` gives them back: 6 GiB of system image, 1.9 GiB on disk); toybox
  `dd conv=sparse` writes nothing at all.
- /metadata has to arrive formatted. Tethered, the host made it with mkfs; an empty
  file gave the "Invalid feature flag" loop of system_server again. The install
  script now supplies one, and the fstab entry is `formattable` for the next build.
- From LineageOS 19.1, "reboot to recovery" (`adb reboot recovery`, or the power menu
  with advanced restart) starts LineageOS 24: 98 s to the setup wizard. Reading
  /system runs at 250 MiB/s and writing /data at 91 MiB/s, against 30 MiB/s over USB.
- **Leaving it is the open end.** A restart from the mainline kernel straight into the
  stock kernel ends in a restart loop with a 16 s period (preloader, LK, and back;
  nothing in the stock kernel's `last_kmsg`). It happened on 2026-11-22 and again
  here, with the fastboot flag cleared (`cappu_spike.fastboot=0`, new). So the flag
  stays set and every exit from LineageOS 24 lands in LK's fastboot, from where
  `fastboot reboot` starts LineageOS 19.1 and `fastboot oem reboot-recovery`
  LineageOS 24. Without a host, a long press of the power key in fastboot should do
  the first; not tried yet, and neither is powering off.
- The loop can be left without touching the tablet: the preloader is on USB for two
  seconds at every start, sends "READY", and takes a boot mode in return
  (`tools/preloader-mode.py FASTBOOT`, answered with "TOOBTSAF"). That ends the need
  for someone to hold Volume-Down.
- The stock kernel's GPU table tops out at 598 MHz and 0.975 V
  ([captures/gpu-clock-registers-stock.txt](captures/gpu-clock-registers-stock.txt)):
  the mainline setup already runs the GPU at its highest clock.

## Keys, their light, and Wi-Fi under Android (2026-11-23, late)

First report from use: the three keys below the screen stay dark, and Wi-Fi does not
come on.

- **The keys are touches.** The FT5426 reports a finger on one of them as a contact
  outside the display, always at y = 2108 and x = 90, 270 or 450 (the stock driver
  compares for exactly these values and sends MENU, HOME, BACK). The kernel has had a
  generic description for this since 6.13, a `touch-overlay` node with one segment per
  button, but edt-ft5x06 did not use it. It does now (`Input: edt-ft5x06 - support
  buttons described as a touch overlay`):
  contacts go through `touch_overlay_process_contact()` first, a lift-off in a slot
  that is not a touch leaves the slot alone, and the driver counts frames, which is
  how the overlay code tells a held button from a released one. The board file maps
  the three to `KEY_APPSELECT`, `KEY_HOMEPAGE` and `KEY_BACK`.
- **Their light** is one GPIO (11; stock `led_io` of the tps61158 node, driven as
  "button-backlight"): a `gpio-leds` node, on from boot. Nothing switches it with the
  display yet.
- **Wi-Fi** needed three things in the image, none in the kernel (wlan0 was there):
  `wpa_supplicant` and `hostapd` with the nl80211 settings and the
  `android.hardware.wifi` feature file; *no* `android.hardware.wifi-service` (built
  on the fallback library it registers, fails to start with "Can not initialize the
  vendor function pointer table", and the framework gives up on a HAL that is declared
  but does not start; with none declared it drives the chip through wificond and the
  supplicant alone); and `/data/vendor/wifi/wpa/sockets` created by init, without
  which the supplicant cannot add the interface ("Conf file does not exist"). With
  those: Wi-Fi on, scan results from 2.4 and 5 GHz.

## Google apps, the GPU as default, and which cores draw (2026-11-24)

- **Google apps** are built in: MindTheGapps for Android 17, the buildable tree
  (gitlab.com/MindTheGapps/vendor_gapps, branch `cinnamonbun`) cloned to `vendor/gapps`
  and inherited by `lineage_cappu_ml.mk` when it is there (`WITH_GMS=false` builds
  without). Play services come as an APEX in this release
  (`com.google.android.gmssystem`), the Play Store and the setup wizard as privileged
  apps. Installed with a fresh data image, the first boot (134 s) ends in Google's
  setup wizard. Speech Services crashes twice during that boot ("Cannot access
  credential-protected data from direct boot") and leaves a dialog to close; whether
  it does so at every boot is not known yet.
- **The GPU is the default** now; `persist.vendor.cappu.gfx=sw` selects software
  rendering (OpenGL ES 3.1 instead of 2.0, about half the speed).
- **The app in front goes to the A72 cores.** Sampled during a scroll, an app's render
  thread sat on an A53 half of the time, and both clusters dropped to 0.5 GHz between
  frames. `cpu.uclamp.min` of the top-app group, same benchmark (list in Settings):

  | top-app uclamp.min | vsync to frame completed, median | render thread draw | swap |
  |---|---|---|---|
  | 0 (default) | 23 to 25 ms | 8.7 to 11.7 ms | 4.1 to 4.9 ms |
  | 35 | 20 ms | 6.2 to 10.5 ms | 3.8 to 4.4 ms |
  | 65 | 11.7 to 11.9 ms | 5.4 to 5.6 ms | 2.9 ms |

  65% is above what an A53 can give (capacity 598 of 1024), so the group's threads only
  fit the big cores, and those stay at two thirds of their clock or more while one of
  them runs. Set from `init.cappu.rc` at boot. A power HAL that raises it on touch and
  lets it fall again would be the finer tool.

## A compositor waiting for ever (2026-11-24)

After a day of use the UI was gone: SurfaceFlinger alive, the system server killed by
its watchdog every 78 s for seven hours ("Blocked in handler on display thread"), and
before that SystemUI's finalizer timing out on a `HardwareRenderer` it could not
destroy. `debuggerd -b` on SurfaceFlinger: its completion thread and a layer capture
both in `Fence::waitForever`, the main thread in a call to the composer. The GPU was
runtime-suspended and the kernel log had nothing. Of the driver changes of the night
before, the one that handles fences is the non-blocking `vkQueueSubmit`, so that one
was switched off (`PVR_ASYNC_SUBMIT`, `mesa.pvr.async.submit`). It was the wrong
suspect.

**What it was: the overlay engine locks up when its registers are written late.**
Reproduced the same evening after 36 minutes of scripted use (`android-ui-stress.sh`)
with a trace running (`hangwatch.sh`, `gputrace-setup.sh lean`, `stallcap.sh`):

- The display stops first. The last frame interrupt of OVL0 arrives, a page flip is
  queued 3 ms later, and no frame interrupt ever comes again: every later non-blocking
  commit gets `-EBUSY`, the next blocking one waits on its plane fences. GPU jobs that
  wait for the release of the previous frame are never run, and the GPU idles. That is
  the picture above, and the GPU side of it is a consequence.
- Read from the hung tablet (`disp-regs.sh`): OVL0 enabled, frame interrupt enabled, no
  interrupt pending, and `DISP_REG_OVL_FLOW_CTRL_DBG` frozen at `0x080d2c20` (neither
  idle nor waiting for start of frame). DSI in video mode and busy, the panel answering
  DCS reads. No IOMMU fault.
- The last interrupt was serviced 243 us late with a plane update pending. Of the 8215
  frames in the part of the trace that all CPUs cover it is the only one late by more
  than 150 us with an update pending. The panel's vertical blanking is 33 lines, 264 us.

The board file had dropped `mboxes` from mmsys in the first bring-up (the GCE driver did
not probe then), and without a CMDQ channel mediatek-drm writes the plane registers from
the frame interrupt handler. The MT8173 overlay has no shadow registers: written after
the next frame has started, a layer change stops it for good.

Shown with a test-only parameter that services the frame interrupt late (not kept):

| register writes | interrupt late by | workload | result |
|---|---|---|---|
| CPU, in the interrupt | 0 to 600 us | scrolling (buffer addresses only) | alive, 2500 frames each |
| CPU, in the interrupt | 400 us | apps opening and closing (layers come and go) | dead after 23 s, flow state `0x08072c20` |
| GCE (CMDQ) | 400 us, then 1000 us | the same | alive, 4 minutes each |

That run with the CPU path had the non-blocking submit off, so the GPU driver is not part
of it. Fix: `mboxes` stays on mmsys (the GCE driver probes now), so the hardware applies
the writes at end of frame whatever the CPU is doing. Two sources of late interrupts went
with it: `bq24190_charger` warned about its deprecated battery class on every read by
Android's health service (now once), and the helper leaves the consoles at errors only
(`printk` 4, was 5) before it starts Android, as a console line is written with
interrupts off. All interrupts of this board are on CPU 0.

Not explained: one 2.4 s stall of a trivial GPU job at a screen-off with the old kernel
(the panel was not switched off in that cycle either). 1274 off/on cycles with three job
tests running did not show it again.

## Out of LineageOS 24 without a host (2026-11-25)

Until now every exit from the mainline kernel stopped at LK's fastboot screen (the "fast
boot" flag, RTC_PDN1 bit 13, set at every boot): a restart from the power menu or a
kernel panic left the tablet waiting for a computer. LK acts on a second flag of the
vendor kernel, "reboot recovery" (`rtc_mark_recovery`, RTC_PDN1 bits 5:4 = 01), and the
recovery slot is where LineageOS 24's boot image lives.

`/sys/module/cappu_spike/parameters/exit` takes `fastboot`, `recovery` or `normal`. The
kernel starts with `fastboot`; `init.cappu.rc` writes `recovery` at
`sys.boot_completed`. So:

| exit | lands in |
|---|---|
| restart, panic, watchdog, after Android is up | LineageOS 24 again, about 70 s |
| the same before Android is up | fastboot (a system that cannot boot does not loop) |
| `reboot bootloader` | fastboot; `fastboot reboot` from there is LineageOS 19.1 |

All three checked on the tablet (`reboot`, `echo c > /proc/sysrq-trigger`, `reboot
bootloader`). From LineageOS 19.1 the way in is still its "restart to recovery". The
loop of `normal`, the way back, and power off are in "From one system to the other, and
three things found on the way" below.

## One umount that takes the data partition away (2026-11-25)

Two restarts into fastboot while swapping test libraries in with bind mounts, both
`Kernel panic - not syncing: EXT4-fs (device dm-2): panic forced after error`, both a few
seconds after a plain `umount` of a bind mount whose file is on /data. Before the panic
every read and write of loop2 (the user-data image) fails, with nothing from the eMMC.

toybox `umount` ends with `ioctl(LOOP_CLR_FD)` on the device of what it has just
unmounted ("should be ignored for anything else"). The standalone boot puts a dm-linear
device on each image's loop device so that the fstab's dm-0 to dm-3 hold, and
device-mapper hands the ioctls of a single-target table through to the device below. The
loop device sees a detach request with dm as its only opener and goes into rundown: all
I/O fails from then on (`/sys/block/loop2/loop/autoclear` reads 1). Reproduced with one
`mount -o bind` and `umount` of a test file. The same command on something under /system
or /vendor would have taken those away.

Fix in `cappu-helper`: the linear mapping is two targets (two halves of the image), and
device-mapper does not pass ioctls through a table with more than one. After it the same
umount leaves `autoclear` at 0 and the data partition working. `umount -D` avoids it too.

What made it findable: the console level under Android is 4 now and
`android-reboot.sh` no longer lowers it to 1, so the errors before a panic are in
`/sys/fs/pstore/console-ramoops-0` after the restart. The first time only the panic line
itself was there.

## Mesa 26.3.1 (2026-11-25)

The kernel is Linus's tree of 2026-11-20. Mesa was two release series behind (26.1.6;
upstream is at 26.3.1 with about 270 changes to the PowerVR driver, mostly extensions and
fixes). The patch is merged onto 26.3.1 in `/mnt/aosp/mainline/mesa-android-26.3`
(`android/mesa-26.3-*` here): four trivial conflicts, and two of its changes are upstream
now. It builds for Android with one more host tool (`pdsc_precomp`).

Three things kept it from starting, each of them silent:

- 26.3 reads Android properties into `PROP_NAME_MAX` (32) byte buffers and only with a
  `debug.` or `vendor.` prefix for API 33 and later, so
  `mesa.pvr.i.want.a.broken.vulkan.driver` was cut off and never found: no Vulkan
  device. Patched in `src/util/os_misc.c` (full-length names, unprefixed ones accepted).
- zink 26.3 requires `VK_KHR_maintenance5`. The PowerVR driver has it, but Mesa built for
  Android only advertises an extension from the API level that knows it, and the build
  was configured for 34 (the NDK sysroot's) where the system is 37. `egl: failed to
  create dri2 screen` and nothing else, because zink's "required" message is a
  `debug_printf`. Configured for 37; the message is a logged error now.
- `ZINK_DEBUG=validation` without the validation layer crashes in the error path
  (`zink_destroy_screen`), which cost one wrong turn.

Found with a 60-line EGL program (`userspace/tests/android/egl_probe.c`) and
`android-try-libs.sh`, which bind-mounts a set of libraries in a mount namespace of its
own, so SurfaceFlinger keeps running on what it has. The namespace has to be made
private first (`mount -o rprivate none /`): Android's mounts are shared, and the first
try put the test libraries under everybody.

With it: OpenGL ES 3.1 instead of 2.0 from the same hardware, the render thread's draw
at 2.7 ms (median) instead of 5.5, and the same frame times otherwise (below).

**Installed on 2026-11-26**, with `ro.opengles.version` at 3.1 (196609). It was held
back for a day: in the first half hour on it the firmware recovered from a GPU page
fault (`hwr: counter 2` in `pvr_fw/status`; kernel: "Guilty lockup", fragment then
geometry, fault addresses 0x80002b4400 and 0x80000ed000, the eleventh and twelfth job of
a context) in a process that was gone before it could be named. It has not come back:
75 cold starts of three applications (`android-coldstart-loop.sh`), 6 restarts of the
framework, and then 2 hours 15 minutes and 483 rounds of `android-ui-stress.sh` with the
libraries bind-mounted over the installed ones, no recovery and no hang. The fault is
not explained. `hwr-watch.sh` writes down the process should it happen again, and the
way back is one vendor image: the 26.1.6 libraries, `init.cappu.rc` and the image built
from them are kept beside the Mesa build.

26.1.6 with the non-blocking submit on the fixed kernel, for comparison: 18.7 hours and
3918 rounds of the same without a hang, a stall, a recovery or a restart.

In the vendor image since 2026-11-25: the non-blocking submit is on by default
(`mesa.pvr.async.submit` in `init.cappu.rc`).

Settings list, `SWX=280 android-scroll-bench.sh`, median (90%) in ms, vsync to frame
completed:

| | waits for the previous submission | non-blocking submit |
|---|---|---|
| 26.1.6 | 25.2 (79) | 12.7 (58 to 64) |
| 26.3.1 | 25.2 (88) | 11.6 (62 to 72) |

The time until the frame is on the panel is 50 ms either way: with the non-blocking
submit the wait moves from the application to the queue. On 26.1.6 it ran 90 minutes and
310 rounds of `android-ui-stress.sh` on the fixed kernel without a hang and without a
GPU recovery.

## From one system to the other, and three things found on the way (2026-11-26)

**The 16 s loop was one bit.** The preloader tells a restart from a start by the "auto
restart" bit of the watchdog's mode register (0x10007000 bit 4). The vendor kernel sets
it for a plain restart (`wd_sw_reset(1)`) and leaves it clear for `charger`, `recovery`
and `bootloader`; mainline's `mtk_wdt` never sets it and calls it AUTO_START. So every
reset out of this kernel was, to the preloader and LK, the kind the vendor kernel uses
to ask for a mode: with the fastboot or the recovery flag in the RTC that is what LK
did, and with neither it was the request for the charging mode, which went round
preloader and LK every 16 s. Tried first with `devmem 0x10007000 4 0x22000015` before
the restart: LineageOS 19.1 on adb 44 s later, `ro.boot.bootreason=wdt_by_pass_pwk`,
Wi-Fi connected. The BCM4356 was never the cause. The kernel now sets the bit when it
arms the watchdog; `mtk_wdt` keeps it.

| from LineageOS 24 | lands in |
|---|---|
| Restart, panic, watchdog | LineageOS 24, 20 s to the kernel, about 75 s to the home screen |
| Restart, Recovery (`reboot recovery`) | LineageOS 19.1, 44 s to adb |
| Restart, Bootloader (`reboot bootloader`) | fastboot, 14 s |

"Restart to recovery" is the same entry in both systems and leads to the other one.
It needs Advanced restart (Settings, System, Buttons, Power menu; `settings put
--lineage secure advanced_reboot 1`). Android's init writes a message for the
bootloader to the misc partition before that restart and gives the restart up when
it cannot. The real misc must not get it (LK would start the recovery slot for ever),
so a 4 MiB `misc.img` next to the other images stands in for it (fifth `image` line
in `android-boot-local.conf`, `/misc` in the fstab). `tools/exit-test.sh` runs one
exit and reports where the tablet came out, taking it to fastboot through the
preloader if it loops.

**The clock was 68 years ahead in LineageOS 19.1.** The vendor software keeps the RTC's
year as years since 1968. Mainline's `rtc-mt6397` hands the register to the RTC core
as years since 1900 with `start_secs` at 1968, and for a range that starts before
`start_secs` the core only moves the years after the end of the range: 2026 went in
as 126, which the vendor kernel reads as 2094. LineageOS 19.1 came up with a date in
2094 after every session of LineageOS 24, and what it wrote was wrong the other way.
The driver in our tree adds and subtracts the base itself now. Checked: 19.1 shows
the right date straight after a restart from 24, and the kernel reads the right one
coming back.

That step of the clock (Android corrects it from the network) is what silenced the
helper's serial shell in one boot: it waited 15 s after the handover by the wall
clock, and after a step back of 18 days it waited 18 days. Monotonic now.

**Charging was only set up once, by a process that could not see the charger.**

- The battery went from 95 % to 52 % in three and a half hours on the cable. Measured
  with the charger's own switches (`f_en_hiz`, `f_vindpm`, the gauge's current): the
  tablet idle with the screen on takes 0.69 A from the battery with the input off; with
  the input at 2 A allowed it still took 0.22 A, so the input gave about 0.4 A. The
  charger was holding its input at the 4.60 V floor LK leaves in VINDPM (the chip's
  default is 4.36 V), and each step of the floor changed the battery current like a
  resistor of 1.2 ohm in the cable path would: -215 mA at 4.60 V, -51 at 4.44, +2 at
  4.36, +124 at 4.20, +252 at 4.04. Charging had been fine at 1.4 A into the battery
  on 2026-11-22, so the cable or a plug is the suspect; the floor is 4.36 V now.
- Later the type-C controller stopped reporting an attach at all (reg 9 = 0x20) with
  VBUS and USB data still there, across restarts, a soft reset of the controller and
  every port mode: no pull-up on either CC wire. Same suspect.
- Coming from LineageOS 19.1 the controller has its terminations off; the helper
  switches them on, but the attach took longer than it waited, and the session stayed
  at the 500 mA of a port that advertises nothing.
- The charger goes back to 500 mA by itself when VBUS dips (it detects its input
  again).
- The guard that stops charging when the battery is too warm reads sysfs by path, and
  Android's init takes /sys along into its own root: under Android it read nothing.

The guard now holds descriptors opened before the handover and looks every 15 s:
battery temperature as before, and what the port advertises on CC against the limits
the charger has, setting them again when they differ.

**Power off** works with the cable in; without a cable it has not been tried.
Nothing switched this board off before: no power-off handler is registered (no PSCI
one either), and the kernel then turns a power-off into a halt ("Power off not
available: System halted instead"), with the watchdog stopped for it by the watchdog
core. The first try of the new code (build #76) ended exactly there, before the code
ran: a dark tablet with its USB controller still answering the bus, and a long press
of the Power key the only way out. The log of that boot was still in pstore after
the long press.

What the kernel does now (`cappu-spike.c`, `cappu_power_off()`):

- the vendor's way of switching off, in the prepare stage of a power-off: BBPU
  written with the power hold clear, and a restart 1.5 s later for the case that the
  rails stay;
- a handler of the last stage, with nothing to do, so that the kernel starts a
  power-off at all;
- the watchdog armed again in the reboot notifier for a power-off and for a halt, so
  that neither can end in a hang: whatever does not switch the tablet off is a reset
  31 s later.

With the cable in (build #79): preloader on USB 6 s after `reboot -p`, LineageOS 24's
kernel 9 s later, and the previous boot's ramoops gone, which a restart keeps. So the
rails drop, the cable switches the tablet on again, and LK starts the recovery slot
because the exit flag says so: a powered-off tablet that gets a cable boots
LineageOS 24, it does not sit in a charging screen.

The kernel's boot messages are off the panel since the same build: the helper sends
the VT console's output to the second virtual terminal (`TIOCL_SETKMSGREDIRECT`)
and wipes the first. dmesg, ramoops and the serial gadget get what they got before.
Android's `console` service still puts a shell prompt on the first terminal; nobody
sees it once the compositor has the display.

Also open: the vendor's charging mode itself. A non-bypass reset with no flag is how
the vendor kernel enters it (`machine_restart("charger")` after a power-off with the
cable in), and from this kernel that request loops. Whether it also loops from
LineageOS 19.1 has not been tried.

## The rest of the hardware (2026-11-26, afternoon)

Several things, each worked out from the vendor tree first and then tried on the tablet
one at a time. What was applied is in the device tree, the config fragments,
`tools/cappu-helper.c`, the kernel branch and `android/device-xiaomi-cappu_ml/`; the
test scripts are in `tools/hw-tests/`.

**Bluetooth.** The node was there since the first DTS; missing were the UART1 pin mux
(GPIO96-99, RTS/CTS wired), `CONFIG_BT`/`BT_HCIUART` built in, and the patch RAM in the
boot image's /lib/firmware under the name btbcm asks for (`brcm/BCM4356A2.xiaomi,cappu.hcd`,
the stock `BCM4354A2_001.003.015.0084.0268_ORC.hcd`). hci0 comes up with the host-wake
interrupt registered and goes to runtime suspend. Under Android:
`android.hardware.bluetooth-service.default` binds hci0's user channel. Two things on
the way:

- This Android bakes `<unavailable-feature>` entries into the framework at build time
  (`RELEASE_USE_SYSTEM_FEATURE_BUILD_FLAGS`): taking Bluetooth out of
  `unavailable_features.xml` needs the system image rebuilt, not only vendor. With
  vendor alone the HAL runs and there is no `bluetooth_manager` service.
- The controller comes out of the patch RAM with the address written in that file,
  the same on every tablet. `cappu-btaddr` (vendor, runs once before the stack) writes
  the tablet's own with Broadcom's 0xfc01, from a copy of the MTK NVRAM item `BT_Addr`
  in `/data/vendor/bluetooth/` made once by hand from LineageOS 19.1's nvdata (mounted
  read-only, `noload`, and unmounted again).

State: adapter on with its own address, the pairing page lists devices. Not tried:
pairing, HID, anything with audio (A2DP and HFP are not enabled).

**Audio.** MT8173 AFE I2S1 (with MCLK, 256 fs) to RT5659 AIF1 for playback, RT5659 AIF2
to I2S2 for capture, and the two TFA9891 amplifiers on the codec's AIF3, not on the SoC.
That needs a machine driver (`mt8173-cappu.c`: the generic cards give a DPCM back end a
dummy CPU DAI, and the AFE's I2S DAI never runs) and `nxp,tfa9891` in tfa989x (revision
0x92, TFA9890 register layout, boost off). PCM 0 is capture and PCM 1 playback because
Android's generic HAL takes card 0 device 0 for the built-in microphone. Measured with
a 1 kHz tone and the built-in microphone as the meter (`tools/hw-tests/tone-check.py`):

| What | At the microphone |
|------|-------------------|
| silence | -98 to -107 dBFS at 1 kHz |
| -40 dBFS over the stock route (stereo DAC, PDM, "stereo 2" ADC filter, AIF3) | nothing |
| -40 dBFS over `IF3 ADC Mux` = `DAC_REF` | -41.7 dBFS |
| the same with `DAC1 Playback Volume` 32 and 64 steps down | -53.6, -65.5 dBFS |
| -30 dBFS, left only / right only | -37.2 / -38.8 dBFS |
| Android (Twelve, media volume 15 of 15), -30 dBFS, setup script at -15 dB | -45.6 dBFS |

So the amplifiers play with their DSP bypassed, the vendor's PDM loopback does not
work on the mainline codec driver with the vendor's five register writes, and DAC_REF
with `DAC1 Playback Volume` in front of it is the route. The amplifiers have no
excursion or temperature protection this way: they are off until
`persist.vendor.cappu.audio.speaker` is 1, the kernel refuses a `DAC1 Playback Volume`
above -12 dB, and `cappu-audio-setup.sh` sets -15 dB. How loud that is to an ear, and
whether it may be louder, is not known. Headphones (jack detection through the codec's
JD3, switched in the kernel) and recording from an Android app are not tried.
`docs/audio-vendor-facts.md` has what the stock sources say about each part, with file
and line.

**Sleep.** PSCI 0.1 has no SYSTEM_SUSPEND, so `mem_sleep` offers s2idle only, and with
no cpuidle driver that is frozen tasks, suspended devices and six cores in WFI. What it
needed: the mtu3 fix for a suspend with the gadget connected, three drm/imagination
patches (all four from the Fire HD 10 port, author kept in the commits), no
`cap-power-off-card` on the Wi-Fi slot (brcmfmac otherwise removes the device at every
suspend), and a watchdog that survives the transition: mainline stops it in the first
device phase, which would turn a hanging callback into another dark tablet.
`mtk_wdt.suspend_guard` (1: stopped only while asleep, 2: never) is that. Staged with
`tools/hw-tests/sleep-test.sh`: RTC alarm interrupt, pm_test freezer/devices/platform,
then 24 sleeps ended by the RTC alarm, then Android's own suspend. An attempt is
refused now and then with -EBUSY from alarmtimer (an Android alarm due within 2 s);
that is how it is meant to work.

- The helper holds `cappu-charging` while the charger has a good input, as the stock
  kernel does: a tablet on a cable does not suspend.
- `persist.vendor.cappu.sleep=1` releases the bring-up wakelock after boot. Not set:
  waking by the Power key has not been tried by hand.
- 15 minutes with the charger's input off and Android free to suspend (it sleeps a
  minute at a time, healthd's alarm): 43 mAh, 172 mA. Awake with the panel off just
  before: 373 mA. Deep sleep through the SPM came later, see "Deep sleep".

**USB host.** One SSUSB controller, USB 2.0 only; the TUSB320's ID output is GPIO16, and
host VBUS is the bq24297's boost. `USB_MTU3_DUAL_ROLE`, a `gpio-usb-b-connector` with
`id-gpios` and `vbus-supply`, role switch default peripheral; no kernel driver on the
TUSB320, which stays with the helper in UFP mode, where ID never goes low. Host mode
exists inside a window the helper opens (`@usb-host SECONDS`: DRP with Try.SNK, back to
UFP at the deadline). In the spike with the PC attached: sink, then for a second
"attached as a SOURCE, role host, vbus_stat 3, chg_config 2" (this PC's port is
dual-role), then sink again, and the gadget back by itself at the end. Not tried with
a device on the port. Two findings:

- With `android.hardware.usb.host` declared the Ethernet service runs, takes usb0 (the
  gadget's own network function), starts DHCP on it and removes the helper's address:
  adb over the link gone. An overlay sets `config_ethernet_iface_regex` to `eth\d+`.
- After 18 of Android's own suspends in a row on the dual-role kernel the gadget did
  not answer the host any more (D+ pulled up, UDC "not attached", no interrupts). A
  role switch to host and back brought it back; soft_connect did not. Cause open.
  The tablet was reached over Wi-Fi (adbd listens there too).

**USB, the evening of the same day.** Three findings, in the order they were made.

*The gadget that went deaf has a cause.* Reproduced on demand with a debug hook that
makes the suspend wait for a bus reset and take the port down a chosen time after it
(`tools/hw-tests/cut.sh`, under `pm_test=devices`, no real sleep needed): 108.0 to
108.5 ms after the first reset of an enumeration, which is 3.5 ms after the host's
first GET_DESCRIPTOR and the moment it starts its second reset, the controller was
deaf within three attempts, three times out of three; 40 cuts from 0.04 to 6 ms after
either reset's interrupt did nothing. In the deaf state USB20_OPSTATE reads 0x8 and
POWER_MANAGEMENT 0x64e1, the line is at SE0 and the PC's port reports CCS 0: the
pull-up is not on the wire, whatever SOFT_CONN says. What does not bring it back
(`tools/hw-tests/cure.sh`): the pull-up off and on, DC_SESSION off and on, the VBUS
comparator off for a second (DEVICE_CONTROL goes to 0x81 and back, so the MAC does
see the session go), a pulse of SSUSB_U2_PORT_PDN (OPSTATE stays 0x8 through it), the
PHY's suspend line forced high, the PHY's full-speed termination forced. What does:
the port's MAC reset (SSUSB_U2_CTRL_0P bit 4) or a pulse of SSUSB_U2_PORT_DIS, after
which OPSTATE reads 0 and the usual initialisation brings the gadget back. So the
port's MAC keeps its state machine through a power-down and a clock stop, a system
suspend takes the pull-up away and powers the port down without looking at the bus,
and a MAC stopped in the high-speed handshake of a reset never leaves it. The fix in
kernel (30b921c0b60d) makes a system sleep disable the port and start the device
side from scratch afterwards, as a role switch does. Old and new sequence on one
kernel, the port taken down a set time after the host's first SETUP packet: the old
one dead at 3.5 ms on the tenth cut, the new one back from 136 cuts between 2 and
6 ms, and one sleep with the new sequence revived a port the old one had just killed.

Every real sleep also logged "mfg_26m already disabled" from the GPU's clock and
power-domain driver: its power-on enables its own gate through the clk API, which
cannot resume the provider in the noirq phase, genpd ignores the error, and the
domain counts as on with the clock off. The Fire HD 10 port has the fix (the gate
written directly); taken as 90296b0ba648.

One of the cure attempts read a MAC register while the MAC reset bit was set. That
read hung the tablet, and what followed is the next section's subject.

*Host mode never worked.* On this version of the IP the port takes ID from the PHY,
and mainline's role switch only writes force bits that this SSUSB_U2_CTRL does not
have. With a hub on the cable and the role at host, the PHY showed the hub's pull-up
and the xHCI ports stayed at CCS 0. `phy_set_mode()` from `ssusb_set_force_mode()`
(the T-PHY forces IDDIG in U2PHYDTM1) is the whole fix.

*A hub that brings its own power* is a source to the USB-C controller: the tablet is
attached as a sink, the ID line stays high, and nothing but USB Power Delivery, which
the TUSB320 does not have, could swap the data role. The helper's charge guard does
it by trying: host mode on, attached as a sink, and no host on the gadget for 3 s,
then the port is a host for up to 4 s; a device on the bus by then and it stays one.
The kernel asks the charger for VBUS on every switch to host, and the charger driver
used to switch charging off for that first; it now leaves both alone while the port
has a supply. Android's part: vold checks an exFAT volume with `fsck.exfat -y` and
kills it after 45 s, which a 478 GiB card on a USB 2.0 reader does not make (75 s for
a clean check), so the volume was "unmountable"; the limit is 300 s here
(`android/source-patches/system-vold-fsck-timeout.diff`, a patch to system/vold). With
`android.hardware.usb.host` the volume shows up in the Files app, not under /storage.

**Cameras.** S5K3L8 (rear, 4 lanes) and S5K5E8 (front), i2c3, MCLK from the sensor
interface. Mainline has no driver for either sensor and nothing for the MT8173 sensor
interface, CAMSV or ISP; on the stock system the sensor interface and the ISP are set
up from closed user space. A raw frame from one sensor is about 4000 lines of new
kernel code, most of it reverse engineering. Not started at this point; see "Cameras"
below.

## A watchdog reset that did not come back (2026-11-26)

After the hang above the tablet restarted and then looped: the preloader on USB every
38.6 s, twelve times, nothing after it, and nothing written to the ramoops console by
any of those boots. It was LK, not the kernel:

- from the preloader's leaving USB to its next appearance, 36.00 s every time; a
  kernel that arms 31 s at early_initcall gives 39.1 s (measured on 2026-11-22);
- the recovery flag in RTC_PDN1, which LK clears on every pass that gets that far, was
  still set afterwards;
- a request for fastboot through the preloader was accepted and changed nothing.

The preloader hands LK a reset status: 1 for a timeout of the watchdog with the "auto
restart" bit in the saved mode, 2 for a software reset, 0 otherwise. Only status 1
sends LK into its crash dump (`kedump_mini`), which runs before any boot flag is read:
it parses the stock kernel's mini-dump record at 0x444f0000 (reserved, no-map, in the
DTS) and copies what that points to into the expdb partition. This kernel has set
that bit since the night before (the 16 s loop), so its first reset by timeout was the
first to take that road, and LK does not come back from it; LK's own watchdog then
resets it, which is the same kind of reset again. Where in the dump it stops is not
known. The record was the stock kernel's, intact (the same bytes as in a dump that LK
completed on 2026-11-21, which is still in expdb).

LK skips the dump when the record's first byte is 0x81, which it writes there itself
after a dump. `cappu-spike.c` writes that byte at every start. Checked both ways by
stopping the process that feeds the watchdog:

| Record's first byte | After the watchdog's reset |
|---|---|
| 0x81 (every boot does this now) | one preloader pass, the kernel's gadget 10 s later |
| 0x7f (put back for the test, `lk_dump=1`) | the loop: preloader at +32, +71, +110 s |

The way out of the loop, should it ever be needed again: the preloader's download
protocol answers on this tablet (`tools/preloader-peek.py`: start sequence,
read32, write32), and a read outside the peripheral range makes the preloader reset
by software (status 2). The boot ROM's download mode shows for about 30 s (0e8d:0003)
and the start after it is a normal one. `tools/exit-test.sh` does that by itself when
it sees passes more than 30 s apart. Peripheral registers can be read that way with
nothing booted; DRAM cannot.

Left over from that evening:

- Wi-Fi after such a reset: four connection attempts failed in the first minute and
  Android backed off; switching Wi-Fi off and on connected at once. The second time it
  connected by itself. Not looked into.
- The watchdog was stopped for a restart by the watchdog core and armed again only
  for a power-off and a halt. It is armed again for a restart too now.
- A read of a USB MAC register with the port's MAC in reset hangs the whole SoC:
  mainline has no bus-timeout tracker here.

## Sensors (2026-11-27)

Accelerometer, gyroscope (BMI160), magnetometer (AK09916) and ambient light (CM3232),
built in (`cappu-sensors.config`), with an AIDL sensors HAL of the tablet's own in
`android/device-xiaomi-cappu_ml/sensors` that polls the IIO devices through sysfs. First
tried with the drivers loaded as modules into the running kernel. Since kernel #101 they
are built in and the HAL runs on the tablet: six sensors and AOSP's fusion sensors on
top, gravity with the right sign and a magnetic field of the right size.

- **Mount matrices.** Stock applies them in two places. The accelerometer and the
  gyroscope are turned by the stock kernel (`cust_accel`/`cust_gyro` direction 5,
  hwmsen_helper.c `out[map[i]] = sign[i] * raw[i]`): x' = Y, y' = X, z' = -Z. The
  compass is turned by the stock HAL: `sensors.mt8173.so` offers Bosch's sensor list
  (bstSensorList; MTK's own MagneticSensor is built but never listed), whose sensord
  reads the AK's raw "rawdata" and applies `hw_remap_sensor_data` with g_place_m = 7
  (swap, then negate all three): x' = -HY, y' = -HX, z' = -HZ. `cust_mag` direction 6
  is never used. Both are proper rotations; the frame is Android's portrait natural
  orientation (`wm size` 1536x2048, rotation 0).
- **The parts are not what stock calls them.** The compass answers WIA2 = 0x09, an
  AK09916; its "ASA" registers read 0xff, which the ak8975 driver turned into a scale of
  0.2244 uT/LSB instead of the AK09916's fixed 0.15 (at rest: 347 LSB, 52 uT with
  0.15). The device tree now says `asahi-kasei,ak09916`, and the kernel needs the ak8975
  change that keeps the AK09916 off the fuse ROM (`iio: magnetometer: ak8975: AK09916 has
  no fuse ROM`). The IMU's CHIP_ID is 0xd3: a BMI120 to mainline, a BMI160 "C3" to
  Bosch's stock driver; the driver takes either.
- **BMI160 accelerometer below 12.5 Hz.** The driver offers 0.78125 to 12.5 Hz but
  never sets undersampling (acc_us); set through sysfs, 6.25 Hz and below froze the
  data. The HAL never picks a rate below 12.5 Hz.
- **Noise at rest** (400 samples, the tablet flat): gyroscope variance 0.7e-6 to
  1.3e-6 (rad/s)^2 per axis, bias 0.4 degree/s per axis; accelerometer variance 1e-4
  to 3.5e-4 (m/s^2)^2. Reads through sysfs take about 0.25 ms per BMI160 axis and 12 ms
  per AK axis (the driver measures for every read), hence the HAL's floors of 200 Hz
  and 20 Hz.
- **Calibration** (CDD 7.3.4 and 7.3.2): gyroscope bias from five seconds of
  stillness (variance of gyroscope and accelerometer, gravity not drifting), the
  magnetometer's hard-iron offset from a sphere fitted to readings spread over many
  orientations, both kept in `/data/vendor/sensors/calibration`; uncalibrated
  gyroscope and magnetic field sensors report the bias beside the reading. The file is
  written at most every 10 s, and once more when init's SIGTERM at shutdown comes, so
  the last estimate survives a reboot. Unit tests of the polling, both estimators and
  the store ran on the host (ASan, UBSan, TSan).
- The KTD2026 LED node is used by the light HAL, see "Brightness and lights" below.

## CPU idle states (2026-11-27, read but not tried)

The board file has no idle states, and plain PSCI cpuidle would most likely hang the
tablet. The stock BL31 takes CPU_SUSPEND to a power-down state, runs its suspend path and
leaves the core in WFI with its power domain on. The stock kernel only makes that call
after loading an SPM program that cuts and restores the core's power. The Fire HD 10
port, on the same generation of vendor firmware, tried it: nothing wakes such a core
again, and the port disables the state. Idle states here wait for the SPM work, with deep
sleep.

## Cameras (2026-11-26 to 2026-11-27)

Both cameras work on mainline, through drivers written for this: the Samsung S5K3L8
(rear) and S5K5E8 (front), the MT8173 sensor interface (seninf) with its CSI-2 receiver
and analog PHY, and CAMSV as the capture unit. They are in the kernel branch (`phy:
mediatek: add the MT8173 MIPI CSI-2 receiver analog PHY` and the three commits after
it); `cappu-camera.config` builds them in. `docs/camera-mt8173-registers.md` has the
registers, the bring-up sequence and what is still unknown; `docs/camera-drivers.md` says
why each driver does what it does; the tools that first captured frames are in
`userspace/tests/camera/`.

- **The path.** Sensor, CSI-2 receiver (NCSI2), seninf mux, CAMSV, memory. The stock
  system runs the sensors into pass 1 of the ISP, which closed user space sets up.
  CAMSV is the plain capture unit beside it, and a driver for the MT8365's has been
  posted upstream (in the ISP 3.0 series) to model one on. The register programming
  comes from the stock camera HAL libraries and the GPL ISP driver.
- **Two stock values keep CAMSV's DMA from writing anything.** The stock HAL never runs
  CAMSV on this SoC, so its values for it were never tried: FB_NUM 0 makes the unit drop
  every frame, and its IMGO_SV_CON leaves MAX_BURST_LEN [31:28] at 0, with which the DMA
  issues nothing. The driver gives the DMA one buffer credit per frame and a burst of 8.
- **Formats.** The 10-bit samples arrive in bits [13:4] of a 16-bit word, so the video
  node offers 14-bit Bayer; the black level is 64. Above a certain pixel rate the sensor
  interface hands the capture unit two pixels per clock, and the driver decides that by
  the stock HAL's rule.
- **Modes.** S5K3L8 at 2048x1536 and 4208x3120, S5K5E8 at 2592x1944, all at 30 frames
  per second, and both sensors at once. The sensors' colour bars come out right.
- The device tree gives the rear sensor a rotation of 270 degrees and the front one 90.

Under Android the cameras run through libcamera: its simple pipeline handler with the
software ISP, and its Android HAL, built with Soong for the vendor partition. That took
44 commits on top of libcamera (`android/source-patches/hardware-libcamera.diff`):
14-bit Bayer input and NV12 output for the software ISP, the properties of the two
sensors, buffers from gralloc, streams produced by scaling when the camera has too few,
and a number of fixes to the HAL's handling of requests and fences. The camera service
sees two cameras of hardware level LIMITED. In the LineageOS camera app both give a
preview, photos and video. The camera VTS passes 44 of 46 cases (the two failures are in
LineageOS's AIDL wrapper around the provider, not in the HAL). Of CTS, CameraDeviceTest
passes 26 of 26 and StaticMetadataTest 6 of 7 (testHwSupportedLevel fails on the rear
camera).

It is slow. The software ISP debayers on the CPU and the provider keeps three cores and
more busy. The preview ran at about 15 frames per second, measured in a dim room where
the exposure time sets the rate (with the sensors' test patterns the streams run at 21 to
30). A recording ran at 5 to 9 frames per second with the software encoder and runs at
13 to 15 with the hardware H.264 encoder (a ten-minute recording: 14.7, with the A72
cores throttled most of the time). The ISP hardware is not used at all.

## Hardware video: the VPU, the decoder, the encoders, the MDP (2026-11-27 to 2026-11-28)

Mainline has the drivers (mtk-vpu, mtk-vcodec, mtk-mdp), written for the MT8173
Chromebooks. On this tablet none of them worked at first. `cappu-vcodec.config` builds
them in; the firmware is `mediatek/mt8173/vpu_d.bin` and `vpu_p.bin` of linux-firmware
(version 1.2.0), which this repository does not carry.

- **"wait vpu initialization timeout".** The VPU's TCM is an SRAM that the system power
  manager powers, one bit per 32 KB bank in MD32_SRAM_CON (SPM 0x2c8). The Chromebooks'
  firmware leaves it on; this bootloader leaves all four banks off (the register reads
  0xfff). Writes to the TCM are lost, reads return zero, the firmware download
  "succeeds" and the VPU runs through zeros. The stock kernel clears the bits when its
  MD32 driver probes; mtk-vpu now does the same through the SCPSYS syscon.
- **The MDP completes its jobs and writes nothing.** The firmware runs every job on the
  second pipe (RDMA1, RSZ2, WROT1), whose DMA engines sit behind SMI larb4, and mtk-mdp
  powers only the larb of the MDP device itself, larb0. RDMA1 waits for the SMI for
  ever, the firmware gives up after half a second and reports success. With larb4
  powered the same jobs take 10 to 20 ms and the output is right.
- **A late reply taken for the next one.** When a message to the VPU timed out, its late
  reply satisfied the wait of the next message on the same IPI id, and the MDP then
  dereferenced a NULL pointer (a kernel panic on 2026-11-27). mtk-vpu now keeps the
  state of each id and drops a reply that is owed to a sender that gave up.
- **H.264 access units.** The firmware handles one NAL unit, or the slices of one
  picture, per call, and ChromeOS fed it that way. Android's v4l2_codec2 queues whole
  access units, as the stateful decoder interface documents. The driver now splits the
  buffer and passes the firmware each SPS and PPS on its own, then the slices of the
  picture together. Ryan Brue's tree for the Fire HD 10 (`github.com/ryanabx/linux`,
  "media: mediatek: vcodec: Decode H.264 access units on MT8173") did this first, and in
  the same way.
- Further decoder fixes: drain and end of stream, resolution changes, VP9 super frames
  from cached DMABUFs (2 of 110 frames came out right before), the wait for a key frame
  after a flush, `data_offset`, and room behind a bitstream for the hardware's reader,
  which reads past the end. Encoders: `data_offset` and `bytesperline` of the input, the
  end of a drain, and portrait frames for H.264, which took landscape sizes only.

On the fixed kernel the decoder is bit-exact against FFmpeg for H.264 (Baseline, Main,
High) and VP9 up to 4K and for VP8 at 720p: 161 runs, 18,089 frames. Both encoders work
up to 1920x1088, H.264 in portrait as well (1088x1920).

The decoder writes MT21C, MediaTek's compressed frame format, which only the MDP and a
CPU converter can read. Under Android the converter is `libmt21c`
(`android/device-xiaomi-cappu_ml/mt21c`), a C port of Chromium's MT21 decompressor with
two fixes that upstream lacks (raw chroma half-blocks, and the sign of large values in
the Neon path). v4l2_codec2 with 23 patches (`android/source-patches/external-v4l2_codec2/`)
offers `c2.v4l2.avc.decoder`, `c2.v4l2.vp8.decoder`, `c2.v4l2.vp9.decoder`,
`c2.v4l2.avc.encoder` and `c2.v4l2.vp8.encoder` through the AIDL Codec2 service. 79 of 82
runs of a test corpus through MediaCodec are bit-exact; the three misses are odd picture
sizes in byte-buffer mode, which the software decoders miss too. The hardware VP8 codecs
are ranked behind libvpx. The codec list offered decoding up to 1920x1920 at first, and
offers the panel's size since 2026-12-21 ("Video at the panel's size"); 4K decodes but
does not keep up (about 24 frames per second).

The MT21C format, the converter's tests and its speed are described in
`android/device-xiaomi-cappu_ml/mt21c/README.md`. The test programs are in
`userspace/tests/video/`: `vdec-test` and `venc-test` at the V4L2 level, `c2dec` and
`c2enc` through MediaCodec.

## Brightness and lights (2026-11-27)

The brightness slider did nothing: the composer was refused the backlight (a TI LP8556
on i2c2), and drm_hwcomposer could not tell what scale a backlight has whose driver
reports none. The composer now has access, and a property tells it the scale
(`android/source-patches/external-drm_hwcomposer.diff`). The notification and battery
light is the KTD2026 through LineageOS's light HAL, which needed the brightness set
before the timer trigger (`android/source-patches/hardware-lineage-interfaces.diff`); the
light of the keys is
a GPIO LED.

## Video through the GPU stack, and GPU faults when an app is killed (2026-11-28)

Status at the end of 2026-11-28.

- Installed: kernel #117 (`7.4.0-rc3-ge623b44c7025`) and the vendor image of 15:59
  (Mesa 26.3.1 with `android/mesa-26.3-cappu/0001-0006`; 0007 followed at 22:14, see the
  next section). GPU stack by default.
- Video in the GPU stack: right colours for every decoder (scored against the layer's
  dataspace with `userspace/tests/colour/`: 54 of 54 in-gamut cases, mean error 0.2), 1080p30 at full rate (1785-1799 of
  1801 frames), hardware decoders writing NV12. `debug.sf.treat_170m_as_sRGB=1` is on
  (Pixel's setting; SDR mid-tones slightly darker); `setprop
  persist.vendor.cappu.sdr_video_convert 1` and a reboot turn it off. Still short: 720p60
  (3260 of 3601 frames shown in one run, down to half in others), 4K composition (81 ms
  per frame).
- The kernel can be rolled back on its own again: `cappu-venc-probe` asks the H.264
  encoder at boot whether it takes portrait frames, and init picks
  `media_codecs_portrait.xml` or `media_codecs.xml`. Tested on #108 with this vendor
  image.
- GPU recoveries when an app is killed while it draws (the unexplained fault of
  2026-11-25 in "Mesa 26.3.1" above): the kernel unmapped a dying process's GPU address
  space under its running jobs. 140 of 200 force-stops of a scrolling Settings caused a
  recovery before, none of 250 with `drm/imagination: let a closing file's jobs finish
  before unmapping their VM` (in #117). Mesa was not involved.
- Open: a compute shader's store is lost in 0.2 % of runs of a test program (taken for
  a race with the non-blocking submit, `mesa.pvr.async.submit`, at this point; the next
  section has the cause); WebView pages stay blank
  (no ashmem on the mainline kernel, the renderer cannot use memfd shared memory); the
  camera preview crashes SurfaceFlinger on the SwiftShader stack (format 34; it did before
  these changes too); 1080p30 on the SwiftShader stack starves System UI; rendering into a plane
  view of a multi-planar image locks up the GPU (unused path; `-R` of
  `userspace/tests/vulkan/vkplanes.c`, which checks the image layouts the video path
  uses).
- Long soak on this image: 2 hours 16 minutes, 487 rounds of
  `android-ui-stress.sh` (18:11-20:27): no GPU recovery (`hwr` counter 0 throughout),
  SurfaceFlinger and system_server never restarted, no stall or hang capture.

## Shared memory (ashmem), lost compute stores, and a battery that shut Android down (2026-11-29)

Status on 2026-11-29.

- Kernel branch `cappu-ashmem` (`cappu-mainline` plus six commits; built as #121): the
  Android common kernel's C ashmem driver,
  plus fixes for 7.4's mmap rules. 7.4 refuses an mmap hook that clears VM_MAYWRITE on a
  page-backed mapping. ashmem needs that for read-only regions (every app maps
  system_server's ApplicationSharedMemory read-only), so mm/vma.c gets a local exception
  for a shared mapping whose hook put a shmem file of its own in place. Private mappings
  are now copy-on-write (they faulted with SIGBUS), and the backing file has one mmap hook,
  not two (a WARN). Tested in an x86_64 KVM guest built from the same tree: the unfixed
  driver shows each problem, the fixed one passes the unit test
  (`userspace/tests/ashmem/ashmem-test.c`) with no kernel warning.
  Built, not flashed yet. `CONFIG_ASHMEM=y` is in `cappu-android.config`; it has no
  effect on `cappu-mainline`, which lacks the driver.
- The vendor side is not done: the device tree sets `sys.use_memfd=true` for every
  kernel, and would have to keep it only where the kernel has no ashmem. That ashmem is
  what the blank WebView pages lack is the reading of the logs, not yet shown on the
  tablet.
- Mesa 0007 (installed since 2026-11-28 22:14): shader stores write through again on the
  GX6250. Write-back stores lose 32-byte segments when other processes' fragment work
  runs. That, not the non-blocking submit, was the lost store of the list above
  (`android/mesa-26.3-cappu/NOTES.txt`; the reproducer is
  `userspace/tests/vulkan/asrace.c`).
- Battery: at low charge, LineageOS 24 on mainline turned itself off, even while
  charging (`shutdown,battery`), 30 s into a boot at 18 to 24 % and once while idle.
  Android 17 shuts down as soon as the health HAL reports the capacity level CRITICAL,
  charger or not. A boot draws 1.0 to 1.5 A, more than a PC's 500 mA port gives; the
  battery sags to about 3.44 V and the bq27520 raises its SOC1 and SOCF flags for some
  seconds while its state of charge stays at 18 %. Mainline's bq27xxx driver reports
  SOCF as capacity level Critical and either flag as health Dead. The stock system never
  read those flags and shut down at 0 %.
- The fix is a health HAL of the tablet's own (`android/device-xiaomi-cappu_ml/health`):
  AOSP's default service with one override, Critical becomes Low and Dead becomes Good
  while the level is above 0. With it a boot at 19 % stayed up through Critical and Dead
  from the kernel, and a load test at 18 % through 50 s of them. The shutdown at 0 % is not tried.
- LK's fastboot does not charge the battery (two and a half hours at 18 % without a
  change). A tablet that is low is charged from LineageOS 19.1.

## Deep sleep (2026-12-21)

On the `cappu-rc7-next` branch. The driver is the SPM suspend-to-RAM
driver of the Fire HD 10 port (Ryan Brue) in the form Neur-alx gave it for this tablet in
Nura (`0a56de8cb947`): the PCM program's address moved up by 0x40000000 for 4 GiB of DRAM,
and `SPM_MD32_SRAM_CON` saved and restored. The driver as Ryan Brue wrote it already sets
ACINACTM for both clusters. It loads the vendor kernel's PCM program into the SPM and
leaves the CPUs in WFI with their power on; a wake-up through the EINT controller ends the
sleep (the RTC alarm comes that way, from the PMIC). It registers `platform_suspend_ops`,
so `/sys/power/mem_sleep` offers `s2idle deep`. This tree has the board-file side: an
`mcucfg` syscon and the `spm-suspend` node under `&scpsys`, and `CONFIG_MTK_SPM_SUSPEND=y`
in `cappu-sleep.config`.

| test | result |
|---|---|
| pm_test platform, processors, core (`sleep-test.sh deeptest LEVEL`) | pass (processors on the second try, the first refused by alarmtimer) |
| 10 s deep sleeps ended by the RTC alarm, LineageOS 24 (`deep 10`) | 9 of 10, the tenth refused by alarmtimer (-EBUSY) before any device suspended; two of the nine ended early (8 s, 4 s) on Android alarms; driver log "woke by EINT", CPUs 1 to 5 back, Wi-Fi and panel as before |
| `systemctl suspend` under Ubuntu, RTC alarm 30 s ahead | 3 of 3; Phosh locked as it should, the panel came back, es2gears 28.5 to 30.2 fps after unlocking (28.3 to 28.6 earlier that day) |
| 20 minutes of LineageOS 24's own suspends, charger input off (`autodrain 20 MODE`) | deep: about 27 mA (9 mAh), 1159 of the 1201 s suspended, 22 suspends; suspend-to-idle: 156 mA, 22 suspends |

Android wakes about once a minute for its own alarms, in both modes, so the 27 mA include
those wake-ups. Deep sleep is the default now: `mem_sleep_default=s2idle` is gone from the
built-in command line, and "mem" means deep sleep for Android's autosuspend and for logind
alike. `echo s2idle > /sys/power/mem_sleep` goes back.

Two things a sleep test on Android has to expect. The alarmtimer refuses a suspend with
-EBUSY when an alarm is due within 2 s (`last_failed_dev alarmtimer.1.auto`); one refused
attempt is not a driver fault. And Android's alarms end a sleep early through the RTC, so a
stage that sleeps for a fixed time measures less than it asks for; `autodrain` measures
over a window of Android's own suspends instead. In deep sleep the time suspended is
the time the monotonic clock stood still; a suspend-to-idle without a cpuidle driver stops
no clock, and there the stage adds up the kernel log's "suspend entry" to "suspend exit"
spans of the suspends that were not refused.

After a resume the gadget enumerates again, and on the host NetworkManager takes the
network interface back unless it is set to unmanaged (`tools/link-up.sh`).

Not tried yet: waking from deep sleep by the Power key or the cover, by hand.

## adb under LineageOS 19.1 (2026-12-21)

adb over USB with LineageOS 19.1 on the 3.18 kernel garbled about one stretch of data per
50 to 150 MB and hung now and then. Android 12's adbd uses FunctionFS with AIO only, a path
the stock Android 7 never took, and the 3.18 `f_fs.c` had three upstream bugs on it, now
backported on a local branch of the 19.1 kernel:

- 38740a5b87d5 "usb: gadget: f_fs: Fix use-after-free": `io_data->kiocb->private = NULL`
  after `aio_complete()` wrote into a freed kiocb at every completion (CVE-2016-7912);
- addfc5823dbf "usb: gadget: ffs: handle I/O completion in-order": completions went
  through `schedule_work()` and could reach adbd out of order on six cores; now one
  ordered workqueue per FunctionFS instance;
- d52e4d0c0c42 "usb: gadget: ffs: Fix BUG when userland exits with submitted AIO transfers".

The boot image is the build's `boot.img` with the new kernel, run through
`tools/los-boot-ramoops.py` as before (applied to the old kernel's image, that tool gives
what was in the boot slot byte for byte). `tools/hw-tests/adb-usb-integrity.sh` (whole
files of 256 MiB each way, no pieces, no retries, SHA-256 on both ends) then moved 12 GiB
in three runs: one push arrived damaged, everything else intact, no hang, 900 of 900 shell
round trips. Push 26 to 28 MiB/s, pull 34 to 40 MiB/s (second and third run; the first
timed the push together with the hash). So the rate fell from one damaged
stretch per 50 to 150 MB to one in about 12 GiB, but it is not zero. The damaged push was
not kept; with `KEEP=DIR` the script now fetches a damaged file back a MiB at a time, each
piece checked against the tablet's own hash, and `adb-corrupt-where.py` shows where it
differs and whether the wrong bytes are zeros or a copy of other data from the stream.

## Video at the panel's size (2026-12-21)

The panel is 1536x2048, or 2048x1536 turned: 12,288 macroblocks, half as many again as
1080p. What each part of the video hardware takes, on kernel `7.4.0-rc7-00125-gb7de9ee683d6`:

| part | the panel's size | limit |
|---|---|---|
| decoder: H.264, VP9, VP8 | yes, both orientations, bit-exact (one VP8 fault, below) | 4096x2304 |
| MDP: scaling and colour conversion | yes | 4096x4096; no RGB input |
| H.264 encoder | no | 1920x1088, or 1088x1920 turned; level 4.2 (8,704 macroblocks) |
| VP8 encoder | no | 1920x1088, landscape only |

The encoders' limits come from the VPU firmware (1.2.0 of linux-firmware): it does not
report the capability for 4K encoding, and the driver then caps the size
(`vidioc_try_fmt_out`, `mtk_vcodec_enc.c`). A recording of the whole panel therefore
goes through a scaler first.

Under Android:

- The codec list offered the three hardware decoders up to 1920x1920 and 8,160
  macroblocks, so `MediaCodecList` said no to the panel's size for them and Media3
  went by that. It now offers 2048x2048 and 12,288 macroblocks, with a performance
  point of 1536x2048 at 30 frames per second and measured rates
  (`android/device-xiaomi-cappu_ml/codec2/`). `userspace/tests/video/CodecCaps.java`
  prints what the list says for given sizes, before and after.
- Flat out to a Surface (`c2dec -i -M -l 12`): H.264 57.1 and 55.3, VP9 56.4 and 55.0,
  VP8 54.2 and 53.3 frames per second, upright and turned; the v4l2 service keeps about
  2.9 cores busy, most of it converting MT21C. Every panel-size clip is bit-exact (60
  of 60 frames each), and Glimpse (Media3 1.10) plays them on the hardware decoders.
- SystemUI's screen recorder took the recording's size from the decoder alone: it
  asked for 1440x1920 (10,800 macroblocks), the encoder refused it, and the recording
  did not start. With the decoders at the panel's size it would have taken 1536x2048,
  which only the software encoder takes, and it falls far behind at that size (9 frames
  written in a `screenrecord` test, covering half a second). It now takes the
  largest size that both the decoder and the encoder MediaRecorder tries first support
  (`android/source-patches/frameworks-base-screenrecord-size.diff`): 1088x1450 upright,
  1452x1088 turned, H.264 Main at level 4.2 from `c2.v4l2.avc.encoder`, also while a
  panel-size video plays. `screenrecord` from a shell falls back to 720x1280 by itself;
  `--size 1088x1450` gives the largest.
- At most two hardware decoders run at a time
  (`ro.vendor.v4l2_codec2.decode_concurrent_instances=2`). Glimpse keeps the decoder of
  each viewer opened from outside the app, so a third video opened that way can be
  refused (it showed a playback error once in testing).

Under Ubuntu, GStreamer 1.28.2 had no usable encoder: `v4l2h264enc` and `v4l2vp8enc`
crashed on the first frame. The driver asks for room for 32 more lines of luma and 16
more of chroma than the frame has, and GStreamer then placed the chroma plane inside the
luma plane's memory and wrote past its end (a regression from GStreamer 170dcd58db,
1.22.6 and 1.24.0). With that fixed, `v4l2h264enc` lost the first two frames, the IDR picture among them: the driver
returns the SPS and PPS in a buffer of their own by default, GStreamer took that buffer
for the first frame and dropped the IDR picture as a buffer too many. Ubuntu's own
source package with three patches (`ubuntu/gst-plugins-good/`), built as
`1.28.2-2ubuntu0.7+cappu2` and installed with apt over Ubuntu's, fixes both: 0001
sizes the memory of each plane at the plane's size, 0003 asks for the stream header
together with the first frame (as Chromium does), and 0002 is the upstream 1.28 commit
that gives multi-plane formats an allocation size. With it, 60
frames of the panel clips as NV12 (`userspace/tests/video/gst-panel-test.sh`, PSNR
against the frames that went in by `gst-panel-compare.sh`):

| pipeline | frames | PSNR (Y) |
|---|---|---|
| H.264 1280x720 | 60 | 47.9 dB |
| H.264 1408x1056 | 60 | 44.4 dB |
| H.264 816x1088 | 60 | 48.6 dB |
| VP8 1280x720 | 60 | 43.9 dB |
| VP8 1408x1056 | 60 | 42.2 dB |
| 2048x1536 through the MDP (`v4l2convert`) to 1408x1056, then H.264 | 60 | 42.6 dB |
| 1536x2048 through the MDP to 816x1088, then H.264 | 60 | 44.4 dB |
| 2048x1536 through the MDP to 1280x720, no encoder | 60 | 45.1 dB |

Both encoders at the driver's default bitrate, 4 Mbit/s; H.264 in High profile at level
4.2. For the MDP rows the reference is the panel frames scaled by FFmpeg (lanczos). Two things
to give GStreamer: the caps of the stream, as in `video/x-h264,profile=high,level=(string)4.2`
(without a level it picks the lowest the driver offers, and the stream says level 1.0),
and sizes in steps of 16 lines, which is what the driver enumerates: 1080 lines and
portrait frames taller than 1088 lines cannot be negotiated, so the largest frames at
the panel's 3:4 are 816x1088 upright and 1408x1056 turned.

There is no hardware decoder in GStreamer or FFmpeg on this tablet: the decoder writes
only MT21C, which neither knows, so under Ubuntu hardware decoding is there at the V4L2
level only (`vdec-test`, which converts with the MDP or the CPU, bit-exact at the
panel's size).

One VP8 decoder fault depends on the width. VP8 frames that keep the previous frame's
segment map come out wrong when the picture is wider than 1024 pixels (64 macroblocks).
A stream that sends the map once is right on its first frame only (1 of 90 frames as
libvpx decodes them) at 1104x576, 1280x720, 1920x1080 and the panel's 1536x2048, partly
right at 1040x576 (61 of 90), and right throughout at 1024 pixels and narrower, whatever
the height (1024x2304 and 640x2048: 90 of 90). A stream that sends the map with every
frame is right throughout (60 of 60 at 1920x1080). It is the same under Android and
through V4L2 alone under Ubuntu. `userspace/tests/video/vp8seg-enc.c` makes such streams
with libvpx.

The cause is in how the firmware uses the hardware. VPU firmware 1.2.0 decodes VP8 with
the decoder's row storage in its internal SRAM and keeps the segment map there too, at
a fixed address with room for 64 macroblocks per row. A test kernel that read the whole
SRAM before and after each frame found the map at the same place and of the same size
at 1024 and 1104 pixels wide; it grew with the height only (16 words a macroblock row,
128 rows at 1536x2048). The SRAM keeps its contents from one frame to the next, so the
driver's save and restore of it (which the stock library does as well) plays no part.
MediaTek's own library for this decoder has a mode that keeps the map in a 256 KiB buffer
in memory instead (its address in VLD_TOP 0x3c), and the driver for the later chips
gives their SCP firmware such a buffer, but the VPU firmware's interface has none, and the
firmware sets VLD_TOP 0x2c, 0x3c and 0x40 itself at the start of every frame: values the
test kernel wrote there beforehand were gone after each frame, and the buffer stayed
empty. The kernel cannot move the map, then; a firmware that keeps it in memory would
be needed. The hardware VP8 decoder ranks after libvpx, so only an app that asks for
`c2.v4l2.vp8.decoder` by name uses it.

## A smoother interface on both systems (2026-12-22)

The aim was the interface at full rate on both systems, measured the same way before and
after each change: `tools/los24-uibench.sh` under LineageOS 24 (Settings list scroll, app
drawer, notification shade, recents, three rounds each), and under Ubuntu a full-screen
es2gears in each session with the kernel's GPU job fences
(`userspace/tests/gpu-bench/`).

**LineageOS 24: whole ranges of layers on the GPU.** drm_hwcomposer logged "could not
create drm fb" with -22 for the status bar (1536x56) and for the caption handle over
full-screen apps (200x56). mediatek-drm starts from a 64x64 minimum framebuffer size, and
only the MT8188 and MT8195 data lower it, so ADDFB2 refused both buffers. drm_hwcomposer
composes one contiguous range of layers on the GPU, so with the status bar there and the
scaled wallpaper below it, every layer in between went to the GPU as well: every frame of
the drawer and of recents was a full-screen GPU composition by SurfaceFlinger on top of the
app's own rendering. The OVL takes windows smaller than 64 pixels already (it gets them
whenever a plane is clipped at the screen's edge), and the stock 3.18 kernel only asks for
a size above zero, so the MT8173 data now give a 1x1 minimum. The overlay has a fourth
layer, which mediatek-drm offers as a cursor plane and drm_hwcomposer kept for a cursor;
`ro.vendor.hwc.drm.cursor_plane_as_overlay` (set to 1 in the device tree) lets it take an
ordinary layer. A review of that change found the cursor's geometry rewrite applied to the
ordinary layers on that plane too; an `is_cursor` flag and `DrmPlane::FitToPlane` keep it
to cursors, with unit tests for both.

With more layers on overlay planes two display driver faults showed. The MT8173 OVL
blended premultiplied layers as coverage, applying alpha twice: glyph edges, shadows and
scrims came out too dark. Each layer can choose its blend factors in the upper half of its
PITCH register; the stock kernel with its own hardware composer leaves 0x80a01800 in all
four (source factor one, destination one minus source alpha, pitch 6144), and premultiplied
layers now get the same factors. And the 16-bit plane alpha went into the 8-bit constant
alpha as its low byte, so a layer fading at 50 % (0x8000) got 0 and vanished; it takes the
top byte now.

Two more kernel changes came from the logs. Every move of an app between the cgroup v1
groups failed with "AddTidToCgroup failed ... Permission denied": v1 lets only root or the
task's own uid move a task, and system_server runs as uid 1000 with CAP_SYS_NICE. So the
launcher and System UI stayed in /foreground while ActivityManager had them in TOP_APP,
out of reach of top-app's `cpu.uclamp.min` of 65. A writer with CAP_SYS_NICE over the
task's user namespace may move it now, the rule `setpriority()` already follows. And the
configuration gained writeback throttling, so that a burst of writes cannot take every
request of the eMMC's single queue from the reads an app waits for, and the blkio priority
class that init.rc writes.

The device tree changed along with them. The OVL has no scaler and mediatek-drm refuses a
scaled layer (-ERANGE), after which drm_hwcomposer composed the whole frame on the GPU; the
wallpaper (a 1920x1920 crop shown at 1536x2048) is such a layer.
`vendor.hwc.drm.scale_with_gpu=1` sends only the scaled layers to SurfaceFlinger's client
target, and with the wallpaper's zoom off (`config_wallpaperMaxScale` 1) that target stays
the same through the shade, drawer and recents animations and is reused instead of
composed again, about 20 ms of GPU a time. Task snapshots are taken at 0.6 of the screen
(SurfaceFlinger takes them on the GPU during the home and recents transitions).
SurfaceFlinger's timing went from the legacy phase offsets (wake 1.1 ms after vblank, latch
held 15.2 ms, which gave a Settings fling a 2-1-1 cadence) to work durations of 10.5 ms
for itself and 21.8 ms for apps. Background apps got the A53s, and the ART heap sizes
those for 4 GB (with the 2 GB presets an app collected about twice as often). Wi-Fi's
verbose logging, on in every userdebug build, wrote a third of the main log; it is off
unless chosen in Developer options.

| frames per second while animating | before | kernel, composer and device tree | and Mesa 0017 to 0021 |
|---|---|---|---|
| Settings list scroll | 62.1 | 62.1 | 61.2 |
| app drawer | 17.8 | 37.0 | 37.5 |
| notification shade | 13.9 | 35.7 | 38.7 |
| recents | 17.3 | 28.2 | 28.0 |

(Recents on its own, five rounds: 37.7 in the middle column's state, 27.9 in the last
column's after the soak below had left 16 tasks in it; content or driver, that was not
settled.)
A composer snapshot of an idle screen shows every layer composed by the client; that is
drm_hwcomposer's flattening after a second without change, not a fault.

**Ubuntu: Phosh at 30 frames per second.** phoc's composite alone took 18.3 ms of GPU time
per frame, so Phosh drew at every second refresh with any full-screen client. Replayed off
screen with `compbench`, a full-screen draw of a solid colour took 6 ms and any textured
one about 20 ms. Mesa 26.3.1 rewrites texture samples for 2D views of 3D images when the
feature image2DViewOf3D is on; zink turns that feature on and sampler2DViewOf3D off, so
under zink every 2D sample was a 3D sample with a level of detail worked out per pixel.
Icenowy Zheng's fix on Mesa's main branch (116fd763a9c) gates the rewrite on
sampler2DViewOf3D and went in as 0019. The textured draw then still kept a 16-register
data vector with 14 padding moves, because `pco_shrink_vecs()` left every vec with a
collated source at full size; 0021 shrinks those, and 0020 hardens a check that 0021 makes
reachable. 0017 makes the submission chaining of 0001 the default (it was opt-in, so under
Ubuntu every client waited on the CPU for the GPU at each submission), and 0018 keeps the
load op shaders of render passes instead of compiling them at each one. The details and
the tests are in `android/mesa-26.3-cappu/NOTES.txt`.

| Phosh, es2gears full screen | frames/s | phoc's job | client's job | frames in 181 refreshes |
|---|---|---|---|---|
| cappu16, Ubuntu's phoc | 30 | 18.3 ms | 12.7 ms | 90 |
| cappu21, Ubuntu's phoc | 60 | 10.8 ms | 5.8 ms | 178 |
| cappu21, phoc 0.54.0-1+cappu1 | 60 | 7.8 ms | 2.8 ms | 181 |

phoc drew every surface that has an alpha channel with blending, opaque or not. phoc
+cappu1 (`ubuntu/phoc/`) draws a surface without blending when its opaque region covers
what is drawn of it, as wlroots' scene graph does; Phosh's wallpaper is such a surface, and
blended it made the GPU shade the clear under it at every frame. That is 3.0 ms of phoc's
10.8. It is built the way Ubuntu builds phoc, and its test suite passes (19 of 19; Ubuntu's
own build runs none, its test override in `debian/rules` is mis-indented). GNOME Shell
composited 169 to 172 frames in 181 refreshes. A CPU floor of 65 % (`cpu.uclamp.min`, 666
of 1024, above the A53s' capacity of 598) on the user's slices down to the session and app
slices puts the shells on an A72 when one is free and keeps the clock up while they run,
as top-app's floor does under LineageOS 24; then GNOME gives 181 of 181
(`ubuntu/files/uclamp/`). phoc runs in the login session's scope, outside the floor, and
composited every refresh without it. The Lomiri session
draws at every second refresh, about 16 ms per frame for its compositor and as much for
the client; that was not looked into.

On the way: `mesa-cappu` carries a Vulkan manifest of its own and conflicts with
`mesa-vulkan-drivers`, because the loader opened all eleven drivers of that package, and
lavapipe and radeon each loaded the 145 MB libLLVM. The scripts that write a vendor or
recovery image from Ubuntu sent it compressed with zstd, which the image does not have;
they had never worked from Ubuntu, and use gzip now. And without input Phosh turns the
panel off about 62 s after the session starts, also with an idle delay of 300 s, so the
measurement scripts hold an idle inhibitor (`gnome-session-inhibit --inhibit idle`).

**What limits LineageOS 24 now.** Mesa 0017 to 0021 barely changed its numbers. A trace of
the drawer: every launcher frame has one fragment job of about 19 ms, its whole window.
The render thread spends about 13 ms per frame drawing and handing the frame over, 5.6 ms
of that asleep in eglSwapBuffers until zink's flush thread has submitted (107 of 108
frames), and about 12 ms waiting for a free buffer while the frame before is still on the
GPU. The flush thread's wait is mostly in the kernel, for the GPU firmware, after the
submission itself. The A72 cluster changes frequency about 190 times a second between
1.4 and 2.1 GHz, and the governor's thread runs 2100 times a second; but with both A72s
held at 2.1 GHz the rates stay the same (drawer 36.2, shade 35.5), so the CPU is not the
limit. The GPU's fragment rate is: a 1536x2048 pass that only clears and stores takes
4.6 ms (`fillbench`), about 1.1 pixels per clock at 600 MHz; a textured full-screen layer
makes it 9.1 ms, and each blended full-screen layer adds about 3.5 ms.

**A soak of the result.** One hour of `android-ui-stress.sh` on LineageOS 24 with all of
the above (kernel `7.4.0-rc7-00130-g86cba18691a4`, Mesa 0001 to 0021; `tools/los24-soak-start.sh`
and `soak-monitor.sh`): 244 rounds, no GPU recovery, no overlay interrupt fault, no hang or
stall capture, no system restart, no native crash or ANR. Two Java crashes, both TalkBack's
settings screen with a TransactionTooLargeException of 523 KB: the script opened that screen
once a round, TalkBack added a settings page to its back stack each time, and after about
90 rounds the state it saves no longer fit in a binder transaction. The earlier soaks of the
day show the same pair. That was the test, not the system.

## Fewer offscreen layers, and less work per pixel (2026-12-22)

LineageOS 24 was bound by the GPU's fragment rate (the section above), so the work went
into drawing less: fewer offscreen passes in the interface, and less work per pixel in the
driver.

**Offscreen layers.** HWUI draws a view into an offscreen layer of its own when the view
has an alpha below 1 and overlapping content, a render effect, a stretch, or a hardware
layer type; a trace shows these as `drawLayer` and "alpha caused saveLayer" slices. Each
is a pass of its own size, drawn and then blended back.

- The app drawer: every open and close stretched the list at its end, and a stretching
  view goes through a layer of its own size. The stretch is chosen only by the
  compatibility change 171228096 (`USE_STRETCH_EDGE_EFFECT_BY_DEFAULT`); no theme
  attribute or property turns it off. With the change off for the launcher (`am compat`,
  a test only) the drawer went from 37.4 to 44.9 frames per second, the median frame
  interval from 33 to 16 ms. frameworks/base now has a resource,
  `config_edgeEffectStretch` (default true), that a device sets to false to get the glow
  instead; the device tree's framework overlay does. Settings scrolls at the same rate
  with it, its median frame time from 13 to 8 ms.
- The notification shade: Quick Settings faded with a Compose `graphicsLayer` alpha,
  which goes offscreen with the default compositing strategy (a 1216x1936 layer). With
  `CompositingStrategy.ModulateAlpha` the alpha goes to each draw instead. The shade
  header (a MotionLayout, 1536x112) now says it has no overlapping rendering. 37.9 to 41.0
  frames per second; the header alone is within the noise.
- Recents: the hotseat and the page indicator fade without a layer
  (`hasOverlappingRendering()` false). Offscreen passes fell from about 230 to 59 per
  three openings, but the rate only from 29.0 to 30.5: recents waits for a free buffer
  (20 ms median), not for layers.

The changes are `android/source-patches/frameworks-base-render.diff` and
`packages-apps-Launcher3-render.diff` (two and one commits on local branches), plus the
overlay value in the device tree.

**Per-pixel work in the driver.** Two small programs measured a 1536x2048 pass. In Vulkan
a pass that clears and stores takes 1.75 ms, about 4 pixels per clock, the hardware's
rate; the store is 0.16 ms of it. Through zink, as LineageOS 24 draws, every blended
full-screen layer cost 5.28 ms solid and 8.51 ms textured. The shader dumps showed why:
every fragment shader carried per-pixel code for alpha-to-one, a state that is never on
under zink on this driver, and for a dynamic colour write enable that zink did not need.
Mesa 0022 and 0023 take both out; a blended solid layer costs 3.81 ms, a blended textured
one 7.02 ms. The details and the regression tests are in
`android/mesa-26.3-cappu/NOTES.txt`. Ubuntu has the same libraries (mesa-cappu
26.3.1+cappu23).

| LineageOS 24, frames/s while animating, 3 rounds | start of the day (7321c1a) | interface changes | + Mesa 0022/0023 | as installed (2026-12-23) |
|---|---|---|---|---|
| Settings list scroll | 61.2 | 62.5 | 62.5 | 62.5 |
| app drawer open/close | 37.5 | 45.4 | 51.0 | 51.7 |
| notification shade | 38.7 | 40.6 | 44.0 | 40.8 |
| recents | 28.0 | 35.1 | 38.0 | 36.6 |

The middle columns were measured with the new System UI and launcher bind-mounted, the
launcher update installed to /data and the libraries bind-mounted, all gone at the next
boot; the last column is the system and vendor images written to the volumes. The drawer's
janky frames fell from 50 % to 16 %. Three rounds are noisy: the shade's 44.0 and 40.8 are
the same software.

## The keys, and the Ubuntu desktop by default (2026-12-23)

First report from use: none of the keys work, on either system, and Ubuntu came up in
Phosh, not the desktop.

**What the keys send.** With `evtest` under Ubuntu and `getevent` under LineageOS 24, every
key reached the kernel: power (`mtk-pmic-keys`), the volume keys (`mt6779-keypad`; the
loader leaves its four pins in their keypad functions and the driver sets row 0 and columns
0 to 2), and the three touch keys as `KEY_APPSELECT`, `KEY_HOMEPAGE` and `KEY_BACK` from
the touchscreen (the touch overlay of 2026-11-26). Under Ubuntu nothing acted on them:
GNOME binds none of the three touch keys, and the volume keys have no sound device to
change (sound is still off under Ubuntu). Under LineageOS 24, Android took all three and
acted on them: from Settings, Back and Home returned to the launcher and the left key
opened recents. In the test the power key had turned the screen off before the touch keys
were tried, and Android ignores them with the screen off.

**What LineageOS 19.1 had that 24 did not.** 19.1's tree declares the keys to lineage-sdk,
`config_deviceHardwareKeys` 83 (Home, Back, App switch, the volume rocker) and
`config_deviceHardwareWakeKeys` 64 (only the volume rocker wakes), and its touchscreen has
a key layout of its own (`ft5x46.kl`) that marks the three keys `VIRTUAL`. LineageOS 24 had
neither, so lineage-sdk took the tablet for one without keys. Both are in the 24 tree now:
the values in `overlay-lineage-sdk/` and `keylayout/generic_ft5x06__01_.kl` (Android finds a
key layout by the input device's name, "generic ft5x06 (01)", with every character other
than letters, digits, `-` and `_` turned into `_`). The keys now come with the virtual hard
key flag, and LineageOS's key actions apply to them. The vibration that `VIRTUAL` asks for
does not happen: the tablet has no vibrator (the vibrator service logs each click as
`ignored_unsupported`), under 19.1 as well. Checked by a person on 2026-12-23: power, both
volume keys and the three touch keys.

**Ubuntu.** GDM logs the user in to the session AccountsService has saved for them; that
was `phosh` since the first boot. It is `ubuntu` (GNOME Shell) now, set with AccountsService
on the tablet and in `ubuntu/build-rootfs.sh` for a new image. GNOME has the touchscreen,
its on-screen keyboard comes up for text fields, and rotation follows the sensor. It picks a
scale of 2.67 on its own (576x768 logical pixels).

The touch keys work as they do under Android. The left key opens the overview, the way
Android's recents key shows the open apps. Home opens the application grid, the same
binding Nura (Neur-alx's postmarketOS port) uses. Back is Escape, which closes the overview
or the grid, dialogs and menus. Two of these are GSettings defaults
(`files/90_cappu-touch-keys.gschema.override`). Back takes a small XKB option of the
tablet's own, `cappu:back_as_escape`, which maps `<I166>` (`XF86Back`) to Escape. It is in
`/etc/xkb/symbols/cappu` and `/etc/xkb/rules/evdev`; the rules file includes the system rules
first, so without the option nothing changes. The GSettings default turns the option on. A
first version had Home show the desktop and left Back to the applications. It did not feel
like Android, and few GNOME applications take `XF86Back`.

All of it went onto the tablet with `apply-tuning.sh`: three files, with the schemas
compiled again. The GNOME session was then restarted, and key events were written into the
touchscreen's input device while GNOME Shell's `OverviewActive` was read:

| keys | OverviewActive |
|---|---|
| left | false → true |
| Back | true → false |
| Home | false → true (application grid) |
| Back, Back | grid → overview → closed (GNOME's Escape steps out one level at a time) |

The XKB option was also checked on the build host against libxkbcommon. With it, Back gives
Escape, and Home, the left key, Esc and letters are unchanged. Without it, the `/etc` rules
change nothing.

Open: the light of the touch keys is on whenever the tablet is, as before; 19.1 turned it
off with the screen. LineageOS's button light settings need a "buttons" light in the lights
service.

## Mesa 26.3.3 and hardware decoding in GStreamer (2026-12-23)

**Mesa 26.3.3.** The series moved from 26.3.1 to the 26.3.3 release (`fdf425f`), as
branch `cappu-26.3.3` of `github.com/t-chamb/mesa`; `cappu-26.3` stays as it was
published. Twenty-two of the 23 commits applied as they were. 26.3.3 has f49d97c54ed
("pvr: fix offset for single-plane image views on multi-plane images"), which sets the
plane's offset for a view of one plane, and our 0006 added the same offset to the texture
address: kept whole, the offset would have counted twice. 0006 now gives the view its
plane's extent only. One commit was added: Alex Novak's zink fix from Nura (0024).
zink's shadow blit for an attachment left that attachment's pending clears enabled, so
binding the blit's own framebuffer flushed them, which started the render pass again,
which blitted again, until the stack ran out. The fix saves and zeroes the pending clears
around the blit. The details are in `android/mesa-26.3-cappu/NOTES.txt`, "Mesa 26.3.3".

Checked against the installed 26.3.1+cappu23, per test: the 53 off-screen GLES outputs of
the render test, byte for byte; dEQP-GLES2 (17165 cases: 16989 pass, 63 fail, 110 not
supported, 3 quality warnings) and dEQP-GLES3 (11192: 10529 / 494 / 119 / 50), the same
for every case but two stencil tests of GLES2 (`rbo_rgb565_stencil_index8`,
`tex2d_rgb_stencil_index8`) that fail and pass from run to run with either library (three
more runs of each: both failed every time with 26.3.1, and one of them passed once with
26.3.3); dEQP-GLES31 without `copy_image` (8469 cases: 5534 pass, 147 fail, 2783 not
supported, 5 quality warnings against 5533 / 148), the one difference a synchronization
test (`inter_call.with_memory_barrier.image_atomic_overwrite`) that passed with 26.3.3;
and 3616 dEQP-VK cases (354 / 11 / 3251), identical. The GPU recovered once in each
GLES 3.1 run and seven times in each Vulkan run, the same for both.

**A GPU lockup that was already there.** The first GLES 3.1 run, on the installed
26.3.1+cappu23, had 4002 failures, and 3853 of them were in `copy_image`
(`glCopyImageSubData`): 2612 in `non_compressed`, 1073 in `mixed`, 168 in `compressed`.
They came with about 30000 GPU recoveries: lockups the firmware blamed on the fragment
data master, with a page fault at the same address each time. After the run the kernel's
GPU scheduler hung. The test process was a zombie with one thread asleep in
`drm_sched_entity_kill`, called from `pvr_queue_kill` and `pvr_context_destroy` when the
file was closed, and `pvr_queue_get_job_cccb_fence` warned. No GPU job ran after that,
and the shutdown waited on the process until the power key restarted the tablet. That is
two bugs of their own: the copies that lock up the GPU (Mesa's driver or zink), and a
context teardown in drm/imagination that never finishes after a run of recoveries. Both
are open. The 26.3.3 runs leave `copy_image` out.

Mesa main has a fix whose message names these tests: Frank Bouwer's 8a95af82c82 ("pvr:
Fix creating a 2D view on 3D image"), for regressions in `copy_image` and in GLES3's
`fbo.color.tex3d` that a zink change of October (in 26.3.1 and 26.3.3) set off. It went in
as 0025, and `copy_image` gave the same result for every case as before (3853 fail, 280
pass) with 21863 recoveries; every kind of copy fails, 2D to 2D as well. The cause here is
something else. 0025 stays, as it changes nothing else (the lists above, per case).

**A use-after-free in the GPU driver.** During that work the kernel hit a BUG 22 seconds
after a boot, while GNOME was starting, before any test:

    refcount_t: addition on 0; use-after-free.
    kernel BUG at lib/refcount.c:34!
    Workqueue: powervr-sched drm_sched_run_job_work
     pvr_queue_get_job_cccb_fence+0x16c/0x180
     pvr_queue_prepare_job+0xd0/0x2a0

The scheduler's worker died, and the `copy_image` run on that boot ended with the tablet
hung and the loader in fastboot. `pvr_queue_get_job_cccb_fence()` (upstream's code)
publishes the job in the queue's CCCB fence context, drops the lock and only then takes the
reference it returns. In between, `pvr_queue_check_job_waiting_for_cccb_space()` can find
room, signal the fence and put the job's only reference to it, and the `dma_fence_get()`
that follows works on freed memory. `cbb0ece566e0` takes the reference under the lock. It
happened once in eight boots; the fix is from reading the code, not from a reproduction.

**Decoding in GStreamer.** The decoder writes only MT21C, MediaTek's tiled format, so
GStreamer under Ubuntu had no hardware decoder ("Video at the panel's size"). Alex Novak
had written the two patches for Nura: MT21C as caps of its own, and each decoder whose only
output is MT21C registered as a bin of the decoder and `v4l2convert`, the MDP, which reads
MT21C and imports the decoder's buffers as dma-bufs. Ported to Ubuntu's 1.28.2 they are
0004 and 0005 of `ubuntu/gst-plugins-good/`. The port had two bugs, both in 0004:

- The plugin crashed while loading, and GStreamer then blacklisted it (encoders and all).
  `gst_element_register()` runs the raw decoder's class_init at once, which frees its
  class data, and the bin's data was read from it afterwards. The original has the same
  order. The bin's data is now filled in first.
- `v4l2convert` refused the decoder's output: "does support non-contiguous planes". 1.28
  marks a two-plane format by the branch that maps caps to a fourcc (`fourcc_nc`), where
  main has a flag in its format table, and the port had taken the one-plane branch.

That gave pictures, and a comparison with the software decoders (openh264, libvpx) on the
same streams gave identical frames for VP8 and VP9 at 1280x720 and 1920x1080 and for
H.264 at 1280x720. H.264 at 1920x1080 was at 19.5 dB: the top rows were exact, row 1060
of the hardware's picture was row 1068 of openh264's, and the bottom rows were black. The
MDP was scaling 1088 rows into 1080. GStreamer takes the visible size from
`V4L2_SEL_TGT_COMPOSE_DEFAULT`, which the stateful decoder interface says equals the crop
rectangle, and mtk-vcodec answered it with the coded size. (Android's codec2 HAL and our
own tools read `V4L2_SEL_TGT_COMPOSE`, which was right.) The kernel commit `9918dd7deffd`
answers both from the stream's crop. With it, all six streams decode identically to the
software decoders, frame for frame, and no frame is copied on the way into the MDP.

The test streams come from the tablet's own encoders where they can make them
(`v4l2h264enc`, `v4l2vp8enc`) and from openh264 and libvpx otherwise. The encoders take
sizes in steps of 16 from 160x128, so not 1920x1080, and `v4l2h264enc` writes the baseline
profile by default, which the decoder refuses (it takes constrained baseline, main and
high). The script is `userspace/tests/gpu-bench/gst-decode-check.sh`, with
`gst-decode-cmp.py` on the host.

Installed on 2026-12-23: mesa-cappu 26.3.3+cappu25.g41634a2-1 under Ubuntu, a vendor volume
with the same commits under LineageOS 24 ("OpenGL ES 3.1 Mesa 26.3.3 (git-41634a2624)"),
gst-plugins-good `+cappu5` under Ubuntu, and `boot-lvm-rc7-perf5.img` in the recovery slot
(7.4.0-rc7-00132-gcbb0ece566e0). LineageOS 24, frames per second while animating, three
rounds, against the images installed in the morning, with 0024, and with 0025 and the
kernel fix: Settings list 62.5, 62.5 and 62.3, app drawer 51.7, 52.2 and 50.6, notification
shade 40.8, 43.1 and 45.4, recents 36.6, 36.9 and 35.8; the same within the noise.

**The copies that locked up the GPU.** `copy_image` failed in every form, 2D to 2D as well,
so the next step was a small Vulkan program outside dEQP: copy an image into a buffer and
back, and map each wrong pixel to the source pixel it came from. Uploads were right; reading
back into a buffer went wrong only when both the row length and the height were odd (3x3:
7 of 9 pixels wrong, 65x63: 3304 of 4095 and two GPU recoveries). The transfer code doubles
an odd row pitch and splits the rows into two clip rectangles that cannot be merged, so such
a copy writes through two render targets in one pass. A dump of the transfer state per pass
showed the second render target's PBE words two words after the first one's, while the code
that packs them writes three and the firmware reads three per render target: the second
target's address word landed in the first target's byte mask, and the second target was read
from the wrong place, a bogus address and a page fault for the larger copies. With the
words three apart (0026) the 3x3 case still lost its middle row once each pass was limited
to one clip rectangle: the DRM winsys submitted only the first pass of a transfer with
several, the check for one being an assert that release builds drop (0027). Both bugs are in
Mesa 26.3.3 and in main, and both fixes are on `t-chamb/mesa` `cappu-26.3.3` (53ed71b).

With them `copy_image` passes all 4133 cases (280 before) with no GPU recovery (21863), and
nothing passes less elsewhere: GLES3 has 403 more passes (shader derivatives, texture
specification, framebuffer blits; recoveries in the run from 67 to 1), GLES2 48 (texture
specification and formats, NPOT renderbuffers, read-back), VK 4, and the image and buffer
copies of dEQP-VK's `copy_and_blit.core` all pass (431 supported of 2564). Details per test:
[../android/mesa-26.3-cappu/NOTES.txt](../android/mesa-26.3-cappu/NOTES.txt). Installed the
same evening: mesa-cappu `26.3.3+cappu27.g53ed71b-1` under Ubuntu and a vendor volume with
the same commits under LineageOS 24 ("OpenGL ES 3.1 Mesa 26.3.3 (git-53ed71bfe1)"), with
`boot-lvm-rc7-perf5.img` still in the recovery slot.

**GNOME's on-screen keyboard** did not fit: at 576x768 logical pixels GNOME Shell sized it
to a quarter of the height, 192 pixels, while it needs about 226, and the bottom row of keys
was below the screen. Its clamp to the keyboard's minimum height measured that minimum
while its own earlier height was still set, and so read that height back. A rebuild of
Ubuntu's gnome-shell with the size unset before measuring (`50.1-0ubuntu1.5+cappu1`,
[../ubuntu/gnome-shell/](../ubuntu/gnome-shell/)) fits all four rows.

## The menu in the boot slot, 19.1 in the recovery slot (2026-12-24)

**The problem.** Since the conversion of 2026-12-20 the boot slot held LineageOS 19.1 and
the recovery slot the boot menu. LK picks the slot, and LK cannot be changed (secure boot
is fused on, [boot-chain.md](boot-chain.md)). A cold power-on always loads the boot slot;
LK loads the recovery slot only for the RTC's recovery flag (RTC_PDN1 bits 5:4 = 01), a
`boot-recovery` message in `misc`, or Volume Up held at power-on. So a power-on went to
19.1 unless Volume Up was held, and restarts reached the menu only because the systems set
the RTC flag. A permanent `boot-recovery` message in `misc` was considered and dropped:
LK reads it before the keys, so Volume Down would no longer reach fastboot, and 19.1 would
have been unreachable without more tricks.

**The swap.** The boot slot now holds the menu image (`spike/boot-loader2.img`, kernel
7.4.0-rc7-00134-gf3f84e86b395, built by `tools/mkandroid-bootimg.sh` with
`CONF=android-boot-lvm-loader.conf IMG=boot-loader2.img`), and the recovery slot 19.1's boot
image, made by `lineageos-19.1/mkboot19.sh` from the old boot-slot image as donor and then
`tools/los-boot-ramoops.py`: same ramdisk, device tree and command line, only the kernel
new. `mkboot19.sh` had to learn one thing for that donor: its OS version word is 0, which
unpacks as 0.0.0 and "2000-00", and mkbootimg does not take that patch level back, so the
script now leaves both options out for such a donor. Both slots were written from Ubuntu
with `dd` (`conv=fsync`) after checking `PARTNAME` in each partition's `uevent`, then
compared with the images by `cmp`.

Three things had to change with it:

- **19.1 started from the recovery slot gets `RECOVERY_BOOT` from LK** and its 3.18 kernel
  acts as a recovery: `mtkfb_blank()` returns without blanking, so the screen never goes
  off and the tablet never suspends, mtkfb treats the panel as in factory mode, and the
  fuel gauge takes its start value from the RTC. The kernel patch 0004 ("cappu: the
  recovery partition holds Android: boot it as a normal boot", branch
  `cappu-19.1-ffs-aio`) takes that mode as `NORMAL_BOOT` in `mt_boot_common.c`
  ([../lineageos-19.1/README.md](../lineageos-19.1/README.md)).
- **The mainline kernel's exits** (`cappu-spike`, commit f3f84e86b395 "soc: mediatek:
  cappu-spike: exits name the menu and LineageOS 19.1", branch `cappu-rc7-perf2`) now
  name places instead of slots: `cappu_spike.exit` takes `menu`, `lineage19` or
  `fastboot`. The default stays `fastboot` until a system writes `menu` once it is up,
  so a failure before that still ends in fastboot and cannot loop. The old names mean
  what they meant before (`normal` is `lineage19`, `recovery` is `menu`), and
  `cappu_spike.fastboot` is the same switch as a boolean (off is `lineage19`). Which
  slot the menu is in comes from LK's boot mode in `atag,boot`: 2 means the recovery
  slot, anything else the boot slot. kexec passes LK's `/chosen` on, so a system the menu
  started sees the mode LK used for the menu. The kernel logs "cappu-spike: LK started
  the menu in boot mode 0: the menu is in the boot slot" and sets the RTC flags to match;
  the restart word `recovery` is `lineage19`. One kernel works with either layout.
- **Charging while off.** LK's charging mode (KPOC, boot mode 8) loads the boot slot, so
  the menu now handles it: the helper reads the mode from `atag,boot` and shows
  "Mi Pad 3 / Charging: N % / Power key: boot menu" on the console. The screen goes dark
  after 30 s, any key lights it again, and Power (or Enter) while it is lit goes on to the
  menu. Unplugging the charger (the charger's `pg_stat` 0 twice, read every second) syncs
  and powers off. Charging is set up as on every start of the menu; the 120 s dead-man
  restart and the host-silence watchdog are stopped while it waits (`charging_wait()`,
  `lk_boot_mode()` and `screen_blank()` in `tools/cappu-helper.c`). Before the swap a
  power-off with the cable in started 19.1's own charging mode; that is no longer reached.

Ubuntu's `cappu-tablet` 0.4 writes `menu` (`cappu-boot reboot`,
`cappu-restart-to-menu.service`), and Ubuntu and the LineageOS 24 entry both run kernel
7.4.0-rc7-cappu-00134-gf3f84e86b395. LineageOS 24's `init.cappu.rc` still writes
`recovery`, which with this kernel means `menu` (read back on the tablet: `exit` says
`menu`); it changes with the next vendor image.

| key or command | lands in |
|---|---|
| power-on, no key | the menu, LineageOS 24 after 5 s |
| power-on, Volume Up | LineageOS 19.1 |
| power-on, Volume Down | fastboot |
| plain restart from 19.1, LineageOS 24 or Ubuntu | the menu |
| `reboot recovery`, the power menu's restart to recovery, from any system | LineageOS 19.1 |
| `reboot bootloader` | fastboot |
| the menu's "LineageOS 19.1" entry | LineageOS 19.1 (a restart with the word `recovery`) |
| power-off with the cable in | the menu's charging screen |

Tried on the tablet, all passed:

1. a restart into 19.1 in the recovery slot: `/sys/class/BOOT/BOOT/boot/boot_mode` reads 0,
   and turning the screen off runs `early_suspend` and `lcm_suspend`, so the panel blanks;
2. a plain restart from 19.1: the menu, then LineageOS 24, with the log line above and
   `exit` reading `menu`;
3. a power-off from LineageOS 24 with the cable in: the charging screen; a key lit it, and
   Power opened the menu;
4. a cold power-on without a key: the menu, then LineageOS 24;
5. Volume Up at power-on: 19.1.

Not tried yet: Ubuntu on kernel 134 writing `menu` at start
(`cappu-restart-to-menu.service`), and deep sleep of 19.1 on battery in the recovery slot
(with the cable in, USB keeps it awake). The way back is through fastboot, which Volume
Down at power-on always reaches: 19.1's old boot image to `boot` and the old menu image to
`recovery`.

## Two lessons from 2026-11-22

### A shell that cannot be killed (lesson of 2026-11-22)

The first attempt at unpacking used `cat /tmp/gl-part.* | tar xz 2>&1 | tail -3` and
cost a 15 s hold of the Power key. toybox sh expands the glob unsorted, so `tar` saw a
gzip stream that starts in the middle and exited; and toybox sh leaks the read end of
the first pipe into `cat` itself, so `cat` did not get EPIPE but blocked for good on a
full pipe that it holds open. The helper waited for the command without a timeout, and
nothing else listens on the gadget. Reproduced on the host with the same toybox binary
under qemu.

- `cappu-helper` now keeps reading the command channel while a command runs: a Ctrl-C
  byte (0x03) kills the command's process group, other bytes are kept for the next
  line.
- `spike-shell.py` sends Ctrl-C when a command runs into its timeout, and once when it
  attaches.
- Uploads are plain tar files up to 768 MiB, unpacked by one command without a pipe.

More of the same shell, found the same evening: a `for` loop with a `case` in it never
returned (killed by the new Ctrl-C), and a glob in the middle of a path
(`/sys/class/regulator/regulator.*/name`) is passed on unexpanded. Session commands
are best kept to plain commands on literal paths; `regulator_summary` and
`clk_summary` in debugfs give in one file what a loop over sysfs would.

### The control channel must survive its own changes (second lesson of 2026-11-22)

Switching the gadget from the built-in serial gadget to ACM + NCM for the first time,
nothing enumerated any more: another hold of the Power key. The cause, read from the
retained console after the second attempt: `g_serial` cannot be unbound while its tty
is open (`gserial_free_line()` waits for the last close, uninterruptibly), and the
helper's own shell loop is what has it open. The write to `unbind` blocked until the
hung-task detector panicked the kernel a minute later. The switch is now done by the
shell loop itself after closing the port (`@gadget-net` built-in); in the Android
handover nothing has the port open yet. `cappu-helper` now reverts any gadget change that
the host does not take up within 30 s (unbind the composite gadget, bind `g_serial`
again), and restarts into fastboot if not even that is configured by a host within
20 s. The Android handover falls back to the plain serial shell the same way.
