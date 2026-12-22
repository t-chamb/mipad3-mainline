# Captures

Raw output recorded on the tablet, kept as it came out. The files were at the top level of
the repository until 2026-12-21; [bring-up-log.md](../bring-up-log.md) links them here.
`i2c-devices.txt` and the two display-register files were committed with the first version
of these notes on 2026-11-22, the other three on 2026-11-25. How each was made is given
below as far as the log and `tools/` record it.

Two of them need care:

- The date in the first line of `gpu-clock-registers-mainline.txt`, Fri Nov 22 2086, is
  wrong. The year comes from the RTC: the vendor software and the mainline driver counted
  the RTC's year from different bases until the driver was fixed
  ([bring-up-log.md](../bring-up-log.md#from-one-system-to-the-other-and-three-things-found-on-the-way-2026-11-26),
  the paragraph "The clock was 68 years ahead in LineageOS 19.1"). The day does not match
  the log either, which cites the capture in its section of the evening of 2026-11-23.
- 16 of the 34 lines of `gpu-clock-registers-stock.txt` are failed reads ("devmem:
  /dev/mem: No such file or directory"): there was no `/dev/mem` under the stock kernel.
  Only the frequency table, the state lines and the clock summary carry data.

## i2c-devices.txt

The I2C devices under the stock kernel (LineageOS 19.1), one per line: bus and address,
the device's name, its driver ("-" for none). The last six lines are the bus adapters,
i2c-4 to i2c-9. The command that made the list is not recorded.

The bus numbers are the stock kernel's: buses 4 to 8 are `&i2c0` to `&i2c4` of the board
device tree, and bus 9 is `&i2c6`. The file is one of the sources of
[board.md](../board.md#where-each-board-fact-comes-from), "Where each board fact comes
from", and of [audio-vendor-facts.md](../audio-vendor-facts.md).

## lk-display-registers.txt

The display registers as LK hands them over, with its pipeline still scanning out
(OVL0 -> COLOR0 -> AAL -> OD -> RDMA0 -> UFOE -> SPLIT1 -> DSI0 + DSI1). Read in the boot
spike over its serial shell with `tools/spike-shell.py`, one `cappu-helper dump ADDR LEN`
([tools/cappu-helper.c](../../tools/cappu-helper.c)) per block: 19 blocks, from the mmsys
configuration at 0x14000000 to the two MIPI TX blocks at 0x10215000 and 0x10216000.

The first five lines are the command, twice: as `spike-shell.py` records it, and as the
tablet's tty echoed it, broken by a line of kernel console output and ending in
`spike-shell.py`'s end marker (`CAPPU_DONE_...`). Cited in
[bring-up-log.md](../bring-up-log.md#gpu-on-mainline-renders-correctly-2026-11-22), "GPU on
mainline: renders correctly (2026-11-22)" and "Display on mainline DRM: dual-link DSI works
(2026-11-22)".

## los-display-registers.txt

The display registers under the stock kernel (LineageOS 19.1) with the screen on: DSI0 and
DSI1, both MIPI TX blocks, the mmsys configuration and the display path. Made with
[tools/los-regs.sh](../../tools/los-regs.sh), which reads them through the stock kernel's
dispsys debugfs file and runs on the tablet as root: the 108 register lines are that
script's addresses, in its order. The first line, `mWakefulness=Awake`, is not from the
script; it is the screen state in the form `dumpsys power` prints it.

The stock kernel runs a different path from LK's, RDMA0 from memory with OVL decoupled
([bring-up-log.md](../bring-up-log.md#display-on-mainline-drm-dual-link-dsi-works-2026-11-22),
"Display on mainline DRM: dual-link DSI works (2026-11-22)").

## gpu-clock-registers-mainline.txt

The GPU's clock registers under the mainline kernel with LineageOS 24 (Android 17), with
the GPU busy, as the first line says: the clock muxes of topckgen, MMPLL in apmixedsys, the
GPU's own clock gates (mfgtop) and one infracfg register. The last six lines are samples of
the GPU's runtime PM state with MMPLL and a few of the same registers; in the last two
MMPLL's enable bit is clear, and in the last the GPU is suspended. How the registers were
read and what kept the GPU busy are not recorded, and no script in `tools/` writes this
format.

Cited in
[bring-up-log.md](../bring-up-log.md#a-bit-sluggish-where-the-time-went-2026-11-23-evening),
"\"A bit sluggish\": where the time went (2026-11-23 evening)": MMPLL enabled, 600 MHz.
The date in the first line is wrong (see the top of this file).

## gpu-clock-registers-stock.txt

Reads of the same kind under the stock kernel (LineageOS 19.1). The first line is the path
of the devmem binary, and the register reads failed (see the top of this file). What
carries data:

- the GPU frequency table, five steps from 598 MHz at 0.975 V down to 253.5 MHz at
  0.931 V, in the format of the stock kernel's `/proc/gpufreq/gpufreq_opp_dump`;
- the first six lines of `/proc/gpufreq/gpufreq_var_dump` (396.5 MHz at the time);
- the GPU's part of the clock tree, in the columns of debugfs `clk_summary`.

The two `/proc` names are those of the 19.1 kernel's `mt_gpufreq.c`, whose output these
lines match; the commands themselves are not recorded, and neither is what the GPU was
doing. Cited in
[bring-up-log.md](../bring-up-log.md#standalone-lineageos-24-from-the-tablets-own-storage-2026-11-23-night),
"Standalone: LineageOS 24 from the tablet's own storage (2026-11-23 night)": the mainline
setup already runs the GPU at its highest clock.

## glmark2-zink-gx6250.txt

glmark2-es2-drm 2023.01 (an Alpine edge package) full screen at 1536x2048 in the boot
spike on 2026-11-22: OpenGL ES 2.0 through zink on the PowerVR Vulkan driver, Mesa 26.1.6
from Alpine's packages. All 33 scenes ran, score 59. Cited in
[bring-up-log.md](../bring-up-log.md#opengl-es-through-zink-glmark2-wi-fi-scan-2026-11-22),
"OpenGL ES through zink, glmark2, Wi-Fi scan (2026-11-22)". The Mesa in use now is a
different one: 26.3.1 with the sixteen commits described in
[android/mesa-26.3-cappu/NOTES.txt](../../android/mesa-26.3-cappu/NOTES.txt).
