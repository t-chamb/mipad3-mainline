# GPU measurements

The programs and scripts behind the numbers in
[`android/mesa-26.3-cappu/NOTES.txt`](../../../android/mesa-26.3-cappu/NOTES.txt), in its
sections "Opaque draws that were never opaque" (patches 0008 to 0014) and "Uniforms read
from memory in every fragment" (0015 and 0016). The numbers and what they mean are
discussed there; this file says what each piece measures and how it was run.

The tablet ran Ubuntu 26.04 for all of it: OpenGL ES through zink on the PowerVR Vulkan
driver, in the Phosh session or off screen
([docs/ubuntu.md](../../../docs/ubuntu.md)). Like the other test programs, these are a
record of what was measured, in the state they were last used. The scripts carry the
paths of the machine they were written on (`/mnt/aosp/...`); this directory was
`/mnt/aosp/tmp/work/linux/bench` there.

## The programs

| File | What it measures |
|---|---|
| `fillbench.c` | What one full-screen compositor pass costs, split into its parts. It renders the way a wlroots compositor does (GLES2 on a GBM device, a surfaceless context, a LINEAR dma-buf bound to a renderbuffer as the frame buffer) and times each variant with `glFinish`: target a dma-buf or a GL texture; old contents cleared or kept; nothing drawn, a solid colour, a texture made in GL or imported from a dma-buf, with nearest or linear filtering, and a half-size dma-buf texture, linear. Then overdraw: 1, 2 and 4 opaque or blended layers drawn back to front, and 1 or 4 opaque or blended layers under one opaque layer on top. Prints the median milliseconds per pass. |
| `compbench.c` | The frame phoc 0.54 draws around one maximized client, piece by piece, with the shaders of wlroots: the clear (`C`), the wallpaper (`W`), the client (`G`), the top panel (`P`), the home bar (`H`, or `F` drawn over the whole output). And single full-output draws that tell what in a fragment shader costs: constant or uniform colours at mediump and highp (`a` to `d`), a texture alone (`t`), times a uniform float (`u`), the XRGB shader (`x`). |
| `rendertest.c` | Draws a fixed set of scenes off screen and writes each one out as raw RGBA, so that two drivers, or two builds of one, can be compared pixel for pixel. The scenes go after what a tile-based renderer with hidden surface removal can get wrong: draw order among opaque, blended and discarding draws, depth and stencil, colour masks, partly covered pixels, derivatives at triangle edges, multisampling and sample masks. "exact" scenes have one right answer for every conformant implementation; "impl" scenes may differ between implementations, but not between two builds of one driver. |
| `rtcmp.py` | Compares two `rendertest` output directories pixel by pixel: for each scene, identical, or how many pixels differ, the largest channel difference and the first pixel. Exit status 1 on any difference. Its usage line names `--exact-only`, which the code does not implement: every scene is compared. |
| `ubotest.c` | Reads uniforms back through a fragment shader, one colour channel per uniform. zink hands the uniform array to the Vulkan driver as the first 16 words of a uniform buffer, and channel N of the pixel shows whether word 5 * N arrived. Prints the pixel; exit status 0 for `ff ff ff ff`. |
| `deqp-caselist.py` | Picks from the Vulkan conformance must-pass list the tests that exercise the pass-type change (0008 to 0014): whole groups where they are small, every Nth test, a fixed and repeatable choice, where they are large. |
| `deqp-caselist-ubo.py` | The same for uniform buffer loads (0015 and 0016): buffer layouts, loads outside the descriptor's range, null descriptors, and the ways a descriptor reaches a draw. |
| `deqp-batch.py` | Runs `deqp-vk` over a case list and writes one `test<TAB>status` line per test. A crash or a hang costs one test (recorded as Crash or Timeout; a hang is TIMEOUT_S seconds without a finished test, default 120), and an interrupted run continues where it stopped. The driver is whatever the environment selects (`VK_DRIVER_FILES`). `DEQP_BIN` names another test binary (`./deqp-gles3` and so on) and `DEQP_ARGS` adds arguments to every run of it. |
| `gles-caselist.sh` | The OpenGL ES case lists: from the AOSP must-pass lists of GLES 2, 3 and 3.1, the groups that sample textures or render into them (texture, fbo, pbo and the texture built-ins of the shader tests). Writes `gles-cases-MODULE-tex.txt` beside itself. |
| `deqp-cmp.py` | The tests whose result differs between two `deqp-batch.py` runs, with a count per change of status. Exit status 1 if any differ. |
| `jobstat.py` | Reads the `trace.txt` of the trace scripts and prints the time recorded and the number of vblanks, then for each GPU scheduler queue the client, the number of jobs, how many took over 2 ms, the median of those, and the longest. |

Their usage lines:

```sh
fillbench [DEVICE [WIDTH HEIGHT [FRAMES]]]     # default /dev/dri/renderD128 1536 2048 12
compbench [SCENE ...]                          # a scene is a string of the letters above
rendertest OUTDIR [DEVICE]                     # DEVICE: a DRM render node; without it, surfaceless
rtcmp.py DIR_A DIR_B
ubotest
deqp-caselist.py MUSTPASS_DIR > cases.txt
deqp-caselist-ubo.py MUSTPASS_DIR > cases.txt
deqp-batch.py DEQP_DIR CASELIST RESULTS.tsv [TIMEOUT_S]    # env: DEQP_BIN, DEQP_ARGS
gles-caselist.sh [MUSTPASS_DIR]                # default: the build-deqp-gles.sh build's mustpass/
deqp-cmp.py BASE.tsv NEW.tsv
jobstat.py REPORT                              # REPORT: the trace.txt of a trace-*.sh run
```

`MUSTPASS_DIR` is the directory with `vk-default.txt` in the conformance test sources,
`external/vulkancts/mustpass/main`. The case lists the runs used (`deqp-cases*.txt`,
`gles-cases-*.txt`) are not in the repository; the `deqp-caselist*.py` scripts and
`gles-caselist.sh` make them.

## Scripts that run on the tablet

The `trace-*.sh` scripts run as root (they write to `/sys/kernel/tracing`) and start
the client in the session of the user with uid 1000, with `sudo -u #1000` and that
user's `XDG_RUNTIME_DIR`, `WAYLAND_DISPLAY=wayland-0` and session bus. Each writes
`trace.txt` and `client.log` into OUTDIR, for `jobstat.py`.

| File | What it does |
|---|---|
| `trace-gears.sh` | `es2gears_wayland` full screen in the Phosh session, with GPU scheduler, fence-wait and vblank events recorded for 3 s after it settles, and the client's Wayland protocol log. `trace-gears.sh OUTDIR [VAR=VALUE ...]` |
| `trace-session.sh` | `es2gears_wayland` in whatever Wayland session runs, with the same events for 3 s. `trace-session.sh OUTDIR [es2gears option ...]` |
| `trace-shm.sh` | 3 s of GPU scheduler events while a terminal that draws on the CPU (GTK's cairo renderer) scrolls text, so that the only GPU work is the compositor's. `trace-shm.sh OUTDIR` |
| `trace-cmd.sh` | Any command in the Phosh session: waits SETTLE seconds, records GPU scheduler and vblank events for RECORD seconds, then stops the command. Its usage line calls it `cappu-trace OUTDIR SETTLE RECORD CMD...`. |
| `gears.sh` | `es2gears_wayland` full screen in the Phosh session for SECONDS; prints the frames per second. `gears.sh SECONDS [VAR=VALUE ...]`. It has no `sudo` of its own and runs in the session user's environment, which `tablet-driver.sh sh` gives it. |

`trace-cmd.sh` and `trace-gears.sh` start their client with
`MESA_LOADER_DRIVER_OVERRIDE=zink`, `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1` and
`ZINK_DEBUG=rp`.
`trace-session.sh` takes the override out of the environment and uses what the session
uses; `trace-shm.sh` sets neither.

## Building

`build-bench.sh` builds:

- `rendertest` for the build machine itself, twice (with `cc` and with `clang-21`,
  against that machine's EGL and GLES libraries): `rendertest.host` and
  `rendertest.host-clang`;
- `rendertest` (with GBM), `fillbench`, `compbench` and `ubotest` for the tablet, with
  `clang-21 --target=aarch64-linux-gnu` against an arm64 sysroot of the tablet's Ubuntu.

The sysroot is the one [`ubuntu/build-sysroot.sh`](../../../ubuntu/build-sysroot.sh)
makes: ubuntu-base 26.04.1 with the -dev packages the Mesa cross build needs, installed
in a chroot under qemu-user, run as root. `gbm.h` comes from a Mesa 26.3.1 source tree.
The script names the three places at its top (`W`, `S` for the sysroot, `M` for Mesa)
as paths of the machine it was written on, and builds in `$W/bench`, which was this
directory there. Set them first. The built programs are not in the repository.

The host builds draw the scenes with the build machine's own driver. NOTES.txt takes
the right answers of the "exact" scenes from llvmpipe and from an NVIDIA driver.

## tablet-driver.sh

Tries a build of the PowerVR Vulkan driver on the tablet without installing it. The
driver goes to `/tmp/pvrtest/LABEL` on the tablet (a RAM disk, gone at the next boot)
with a loader manifest of its own, and only the programs started by this script with
`VK_DRIVER_FILES` use it. The label `installed` stands for the driver the system has.

```sh
tablet-driver.sh push LABEL DRIVER.so   # copy the driver over, write its manifest
tablet-driver.sh awake SECONDS          # hold off suspend on the tablet for that long
tablet-driver.sh fillbench LABEL        # fillbench with that driver -> rt/fillbench-LABEL.txt
tablet-driver.sh rendertest LABEL       # rendertest with that driver -> rt/LABEL/
tablet-driver.sh sh LABEL CMD...        # any command in the user's session with that driver
tablet-driver.sh deqp-push DEQP_DIR CASES   # deqp-vk, its data and the case list -> /var/tmp/pvrtest-deqp
tablet-driver.sh deqp-start LABEL       # run the case list with that driver, detached (hours)
tablet-driver.sh deqp-status LABEL      # how far it is
tablet-driver.sh deqp-fetch LABEL       # results -> rt/deqp-LABEL.tsv
tablet-driver.sh gles-push MODULE BUILD CASES   # deqp-MODULE (gles2, gles3, gles31), its data, the list
tablet-driver.sh gles-start LABEL MODULE   # that list through zink on that driver, detached
tablet-driver.sh gles-status LABEL MODULE  # how far it is
tablet-driver.sh gles-fetch LABEL MODULE   # results -> rt/gles-MODULE-LABEL.tsv
tablet-driver.sh clean                  # end the awake hold (see below for what stays)
```

`clean` deletes nothing: the drivers in `/tmp/pvrtest` go at the next boot, and
`/var/tmp/pvrtest-deqp` (deqp-vk, its data, the case list and the results, about 70 MB)
and `/var/tmp/pvrtest-gles` stay for the next run; systemd-tmpfiles removes them after
30 days unused.

The OpenGL ES tests are the ones `ubuntu/build-deqp-gles.sh` builds for the surfaceless
platform. They render into 256x256 pbuffers (`--deqp-surface-type=pbuffer`, config
`rgba8888d24s8ms0`) through zink on the label's Vulkan driver; zink itself is the
installed mesa-cappu's. They `dlopen()` `libEGL.so` and `libGLESv2.so`, names only the
-dev packages install, so `gles-push` puts two links to libglvnd's libraries in
`/var/tmp/pvrtest-gles/lib` for the test runs alone.

(The script's own header writes `bench/rt/` for `rt/`, the name of this directory on
the machine it was written on.)

How it reaches the tablet:

- ssh and scp as root to the tablet's Ubuntu at 10.77.0.2, over the USB network link
  ([`tools/link-up.sh`](../../../tools/link-up.sh) sets up the host's side). Root takes
  the ssh key that `ubuntu/build-rootfs.sh` puts in for the user and for root.
- ssh runs in batch mode with `known_hosts.mipad3` next to the script as its known-hosts
  file and `mipad3-ubuntu` as the host key alias. That file holds the tablet's host key
  (a line for `mipad3-ubuntu` with the key of the image's
  `/etc/ssh/ssh_host_ed25519_key.pub`). It is not published.
- Programs run in the session of the user with uid 1000, with
  `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1`, `ZINK_DEBUG=rp` and `VK_DRIVER_FILES` naming the
  label's manifest.
- `fillbench` and `rendertest` copy the built programs from next to the script.
  `deqp-push` takes the directory with `deqp-vk` and its `vulkan/` data, which
  `ubuntu/build-deqp.sh` leaves in `$OUT/build/external/vulkancts/modules/vulkan`, and
  a case list from `deqp-caselist*.py`. `deqp-start` runs `deqp-batch.py` on the tablet
  with a TIMEOUT_S of 180.

Results land in `rt/` next to the script: `rt/fillbench-LABEL.txt`, `rt/LABEL/*.rgba`
with `rt/LABEL.txt` (for `rtcmp.py`), and `rt/deqp-LABEL.tsv` and
`rt/gles-MODULE-LABEL.tsv` with their logs (for `deqp-cmp.py`). `rt/` is not in the
repository.

## Scripts that run on the host against Ubuntu

| File | What it does |
|---|---|
| `ubuntu-bench.sh LABEL [VAR=VALUE ...]` | Boot timing, package versions, memory and swap, failed units, enabled services, processes, the journal's error lines (the serial number masked on the tablet), then es2gears full screen in the session for 20 s and once more under `trace-gears.sh`, with `jobstat.py` over the trace. Results in `$OUT/ubuntu-LABEL/` (`OUT` defaults to `/mnt/aosp/logs/bench`). |
| `ubuntu-shot.sh NAME` | A screenshot of the Phosh session through `org.gnome.Shell.Screenshot`, after waking the output and unlocking the session: `$OUT/shots/NAME.png`. |

## Result files

The four `fillbench-*.txt` files come from earlier states of `fillbench.c`: none has the
cases under an opaque top layer, only `fillbench-mesa-cappu-26.3.1.txt` has the `native`
target, and `fillbench-ubuntu-mesa-26.2.4.txt` and `fillbench-experiment-opaque.txt` have
no `target:` line. The first line of the two files
with `git-c85042196a`, `98`, is not fillbench output; where it came from is not recorded.

| File | What it is |
|---|---|
| `fillbench-ubuntu-mesa-26.2.4.txt` | `fillbench` with Ubuntu's own Mesa (`26.2.4-1ubuntu1~26.04.1` in its version line). |
| `fillbench-mesa-cappu-26.3.1.txt` | `fillbench` with Mesa 26.3.1 and patches 0001 to 0007 (`git-c85042196a` in its version line), 12 frames per case. |
| `fillbench-experiment-opaque.txt` | `fillbench` with the driver of `EXPERIMENT-opaque-classification.diff`, three runs: unchanged behaviour, then twice with `EXP_OPAQUE=1`. Each run starts with the driver's log lines of the pass type each pipeline got. |
| `fillbench-experiment-no-color-write-enable.txt` | `fillbench` at 8 frames per case with a driver whose version line is the same (`git-c85042196a`). By its name, an experiment without colour write enable; how that driver differed is not recorded. |
| `EXPERIMENT-opaque-classification.diff` | An experiment on Mesa's PowerVR compiler and Vulkan driver, not a fix. With `EXP_OPAQUE` set in the environment, fragment shaders are not treated as discarding, the sample-mask check is left out, and dynamic colour write enable counts as all on. Its own comment says that is only right for shaders without discard on single-sampled targets. The driver logs the pass type of each pipeline and of the first 24 draws. NOTES.txt explains the pass types and what 0008 to 0014 do about them. |
