# Mi Pad 3 (cappu) audio: facts from the vendor kernel, and where each one comes from

The sound hardware of the tablet is the audio front end (AFE) of the MT8173 family in the
MT8176, a Realtek RT5659 codec and two NXP TFA9891 speaker amplifiers. This file lists what the
stock kernel sources, the stock device tree and the stock userspace files say about it, with
the place each fact comes from. The mainline sound card was written from these facts: the
machine driver `sound/soc/mediatek/mt8173/mt8173-cappu.c`, `nxp,tfa9891` in
`sound/soc/codecs/tfa989x.c` and the audio nodes of `mt8176-xiaomi-cappu.dts`, all on the
kernel branch of this port.

The card runs. Speakers and built-in microphone were measured on the tablet (section 6);
headphones are not tried. Where the measurements settled a question the sources left open, the
section says so. "Not settled" marks what neither the sources nor the measurements settle.

## Sources

| Name used below | What it is |
|-----------------|------------|
| vendor tree | the stock 3.18 kernel sources for this tablet. Paths and file names without another label are relative to it, with line numbers |
| `mt8173_evb.c` | `sound/soc/mediatek/mt_soc_audio_8173/mt8173_evb.c`, the stock machine driver (`CONFIG_SND_SOC_MT8173_MT6391_MACH=y` in `arch/arm64/configs/cappu_defconfig:422`). The `mt_afe_*` files are in the same directory |
| stock DTS | `arch/arm64/boot/dts/xiaomi8176_tb_c9_n.dts` |
| vendor `rt5659.c` | `sound/soc/codecs/rt5659.c` |
| `tfa98xx/` | `sound/soc/codecs/tfa98xx/`, the vendor amplifier driver |
| mainline | Linux v7.4-rc3. Paths labelled "mainline" are relative to that tree, with its line numbers |
| `mixer_paths.xml` | the mixer paths of the stock audio HAL, `vendor/xiaomi/cappu/proprietary/vendor/etc/mixer_paths.xml` in the vendor files of LineageOS 19.1 for this tablet |
| stock audio policy | `vendor/xiaomi/cappu/proprietary/etc/audio_policy_configuration.xml`, same place |
| `tfa98xx.cnt` | the stock amplifier firmware container, `vendor/xiaomi/cappu/proprietary/etc/firmware/tfa98xx.cnt`, same place (sha256 c92f17d2...) |
| LineageOS 24 | paths labelled so are relative to the LineageOS 24 tree |

## 1. Topology

```
SoC I2S1 out, with MCK (256 fs)  ->  RT5659 AIF1    playback, the SoC provides the clocks
SoC I2S2 in                      <-  RT5659 AIF2    capture, the SoC provides the clocks
RT5659 AIF3                      ->  TFA9891 left (0x34) and right (0x37), the codec provides
                                     the clocks
```

Playback, SoC I2S1 out -> RT5659 AIF1:

- `mt8173_evb.c:88-94`, "MultiMedia1": DL1 CPU DAI, codec "rt5659.9-001b" / "rt5659-aif1".
- Pins, stock DTS `:640-645`: GPIO128 I2S1_WS, GPIO129 I2S1_BCK, GPIO130 I2S1_MCK, GPIO131
  I2S1_DO_1.
- Stock mixer: `DL1_Playback_Mux` = `MTK_INTERFACE`, `DL1_I2S1_Clock` = `Low Jitter`
  (`mixer_paths.xml:6,9`).

Capture, SoC I2S2 in <- RT5659 AIF2:

- `mt8173_evb.c:96-103`, "MultiMedia2": UL1 CPU DAI, "rt5659-aif2".
- Pins, stock DTS `:647-651`: GPIO6 I2S2_BCK, GPIO7 I2S2_DI_1, GPIO12 I2S2_WS.
- `mixer_paths.xml:7-8`: `UL1_Capture_Mux` = `UL1_I2S2`, `UL1_I2S_Mclk` =
  `MCLK_SHARE_FROM_I2S1`.
- AFE connection I03/I04 -> O09/O10: `mt_afe_pcm_capture.c:114-115`.

MCLK: the SoC's I2S1 MCK pin (GPIO130), 12.288 MHz = 256 x 48 kHz, from APLL2.

- `mt_afe_control.c:1154-1177`, `mt_afe_set_8173_mclk()`: `mt_afe_set_mclk(MT_AFE_I2S1, 48000)`.
- `mt_afe_control.c:1097-1098`: `mclk_div = apll_clock / 256 / sample_rate - 1`; APLL2 =
  24576000 x 8 (`mt_afe_digital_type.h:263`).
- Kept running by `mt8173_evb.c:266-286` ("do not close mclk").
- Codec side: `rt5659->sysclk = 12288000` in vendor `rt5659.c:4733`.

Clock roles: the SoC provides BCK and WS on both interfaces, I2S format, 16 bit.

- `mt_afe_control.c:546-564` (AFE_I2S_CON2: I2S, 16 bit, no slave bit) and `:450-464`.
- `mt8173_evb.c` sets no `dai_fmt` on these links; the codec stays in its reset state, clock
  consumer.

Amplifiers, RT5659 AIF3 -> both TFA98xx: the codec provides the clocks, I2S, 48 kHz, S16,
stereo. The amplifiers are not on a SoC interface.

- `mt8173_evb.c:212-231`, "Left TFA98xx Speaker Port" and "Right TFA98xx Speaker Port": CPU DAI
  "rt5659-aif3", codecs "tfa98xx.9-0034" and "tfa98xx.9-0037", `SND_SOC_DAIFMT_CBS_CFS` (the
  amplifier is the clock consumer).
- Parameters `mt8173_evb.c:74-82` (S16_LE, 48000, 2 channels); DAPM routes `:261-264`.
- The codec forces AIF3 to clock provider in its hw_params: vendor `rt5659.c:4201-4205`.

Echo reference: TFA data out -> RT5659 AIF3 RX -> DAC R2 -> Mono DAC MIXR -> Mono ADC R2 ->
right capture channel (`mixer_paths.xml:93-107`, "adc1"); `mt8173_evb.c:202-211`, "Smart Amp
EC" (rt5659-aif2 <-> rt5659-aif3). The mainline card does not use it: it needs the amplifier
DSP, which mainline bypasses (section 3), and the built-in microphone goes to both capture
channels instead.

Bluetooth SCO: the PCM1 pins GPIO92-95 (stock DTS `:653-659`) and the BTSCO links
(`mt8173_evb.c:112-119`). Not part of the mainline card.

On mainline the machine driver has the same three links: front ends "Capture" (VUL) and
"Playback" (DL1), a back end "Codec" on the AFE's I2S DAI with `rt5659-aif1` for playback and
`rt5659-aif2` for capture, and a codec-to-codec link "Speaker Amps" from `rt5659-aif3` to the
two `tfa989x-hifi` DAIs, fixed at 48 kHz, stereo, S16 as in the stock driver. Everything behind
the AFE runs at 48 kHz stereo; there is no rate converter on the way. The board device tree
muxes the seven I2S pins above.

## 2. RT5659

The codec is on `i2c6` (`i2c@11013000`) at 0x1b; [captures/i2c-devices.txt](captures/i2c-devices.txt)
lists it as "9-001b rt5659" under the stock kernel.

### Power, reset, interrupt

- Stock DTS `:484-496`: interrupt GPIO36 on both edges (`int-gpio`), `rst-gpio` GPIO33,
  `1v8-gpio` GPIO34, `ldo-gpio` GPIO35, `reg-1v8-supply` = VGP2; the pin group at `:694-701`
  drives GPIO33, 34 and 35 high.
- Vendor driver: reset GPIO33 driven high to run (vendor `rt5659.c:5249-5253`, low on remove
  `:5434`), LDO GPIO35 high (`:5239-5243`). VGP2 at 1.8 V only when `hardware_version=` on the
  kernel command line makes `hardware_id` 0, "p1 and before" (`:5213-5224`,
  `drivers/misc/mediatek/boot_reason/mt_boot_reason.c:58-68`).
- On mainline the two GPIO-switched rails are always-on fixed regulators in the board device
  tree (`codec_1v8` on GPIO34, `codec_ldo` on GPIO35), the reset is `reset-gpios` on GPIO33,
  driven high to run the chip as the stock driver does, and the interrupt is GPIO36 on both
  edges.
- The rails matter beyond audio. The bootloader leaves GPIO34 and GPIO35 muxed to PCM0, so the
  codec is unpowered, and the unpowered codec holds SDA and SCL of this bus low, which also
  takes the USB-C controller (TUSB320) off the bus. Either rail on frees the bus (measured;
  [bring-up-log.md](bring-up-log.md), "USB power in the spike").
- VGP2: on mainline it is the cameras' I/O supply, held at 1.8 V by the device tree, whose
  comment calls this tablet a "p2" board; the codec node has no such supply. On 2026-11-26 the
  regulators on mainline read `codec_1v8` and `codec_ldo` enabled and VGP2 disabled, and the
  measurements of section 6 are of that day. Not settled from the sources: which
  `hardware_version` the stock bootloader passes on this tablet. A "p1" board would need VGP2
  at 1.8 V for the codec.

### Jack detection

- The codec's JD3 input, with the interrupt through the codec's GPIO1 to SoC GPIO36: vendor
  `rt5659.c:60-66`, `init_list` ("Jack detect (JD3 to IRQ)", "set GPIO1 to IRQ"). These are the
  same five register values mainline writes for `realtek,jd-src = <1>` (mainline
  `sound/soc/codecs/rt5659.c:4275-4283`).
- Headset type and buttons: `mt8173_evb.c:45-67` (a jack with 4 buttons).
- On mainline: `realtek,jd-src = <1>` in the codec node; the machine driver registers "Headset
  Jack" with four buttons and switches the "Speaker" pin off while headphones are in. Not tried
  on the tablet.

### Outputs

- The headphone jack is on HPO L/R (`mixer_paths.xml:80-83`).
- The codec's own speaker amplifier is unused ("SPO is not used", vendor `rt5659.c:4744-4746`).
- LOUT and MONO: no path in `mixer_paths.xml`. Not settled: whether anything is wired to them.

### Microphones

- Built-in: analogue, on IN3 with MICBIAS2. `mixer_paths.xml:93-95` (adc1: RECMIX1L/R BST3) and
  `:119-121` (builtin-mic -> adc1).
- Headset: analogue, on IN1 with MICBIAS1. `mixer_paths.xml:109-114` and `:127-129`
  (headset-mic -> adc2: BST1).
- Bias routes: vendor `rt5659.c:3749-3755`. Boosts: `mixer_paths.xml:33-36` (IN1 32, IN3 30).
  The stock DTS has no `in*-differential` property.
- Digital microphone: the "digital-mic" path is empty and only "back-mic" uses it
  (`mixer_paths.xml:116-125`); the stock audio policy attaches one microphone (lines 41-44 of
  that file). The stock init list still muxes the DMIC1 pins (vendor `rt5659.c:56-58`). Not
  settled: whether a digital microphone is fitted. Nothing uses one.

### How the playback stream gets from AIF1 to AIF3

The stock route (`mixer_paths.xml:13-28,72-78`):

```
IF1 DAC1 -> DAC1 MIX -> Stereo DAC MIX -> PDM L/R Mux ("Stereo DAC") -> "PDM L/R Playback
Switch" -> "Stereo2 ADC MIX Switch" -> IF3 ADC Mux "Stereo2_ADC_L/R" -> AIF3
```

- The middle step exists in the vendor driver only: vendor `rt5659.c:3896-3900` routes PDMLR
  into "Stereo2 ADC MIX" (a switch on `RT5659_DUMMY_4`, `:2872-2874`), with the register
  settings of `:4738-4743` ("choose gpio function as I2S for I2S3 port", "for I2S3(NXP)") and
  `ASRC_8` in `:55`.
- Mainline has the widgets ("Stereo2 ADC LR", mainline `sound/soc/codecs/rt5659.c:2618`; the
  IF3 ADC Mux value, `:3067`), but nothing feeds "Stereo2 ADC LR". The machine driver adds that
  route and those five register writes.
- Mainline's own alternative is IF3 ADC Mux = "DAC_REF" (`:3068`, `:3126-3127`), which is also
  the reset value of the mux (register 0x002f = 0x1002, `:72`).

Measured (section 6): over the stock route nothing arrives at the amplifiers on the mainline
codec driver, with the vendor's register writes in place. DAC_REF carries the stream, and it is
tapped behind "DAC1 Playback Volume": 32 steps of that control are 11.9 dB at the microphone.
DAC_REF is the route in use. Not settled: whether "STO2 ADC Capture Volume" acts on that route;
the machine driver limits it to 0 dB all the same.

## 3. Amplifiers: two NXP TFA9891

They are on `i2c6` at 0x34 (left) and 0x37 (right).

- Stock DTS `:498-506`: compatible "nxp,tfa98xx" and `reg` only. No reset, interrupt or supply
  is described; the vendor driver would take `reset-gpio` and `irq-gpio`
  (`tfa98xx/tfa98xx.c:3075-3081`).
- The chip, from the firmware: the header of `tfa98xx.cnt` has customer "Cappu", type "9891",
  devices "left" 0x34 and "right" 0x37, and the patch "TFA9891_N1A_11_1_10_NL1_LOUD.patch". The
  vendor driver knows the TFA9891 as revision 0x92 (`tfa98xx/tfa98xx.c:3291`).
- The chip, on the tablet: mainline tfa989x refuses a chip whose revision register does not
  match the compatible, and both amplifiers probe as `nxp,tfa9891`, revision 0x92.

What stock relies on for speaker protection is the amplifier's CoolFlux DSP, loaded from that
container: the patch, `C9_1ohm_0412V01.config`, a speaker model for each side
(`C9_Left_1102V01Xlimited.speaker`, `C9_Right_1102V01.speaker`), volume steps for each profile,
DRC and three filters. Every profile sets CHSA = 2 (the amplifier fed by the DSP) and CFE = 1
(DSP on): bit field at register 0x04, position 6, = 2 and at register 0x09, position 2, = 1,
names in `tfa98xx/tfa9891_tfafieldnames.h:42,67`. The profile is selected by the "TFA Profile"
control (`mixer_paths.xml:37,77`).

Mainline tfa989x (mainline `sound/soc/codecs/tfa989x.c`):

- v7.4-rc3 knows the TFA9890, TFA9895 and TFA9897 only (`:50-52`, `:406-410`).
- It bypasses the DSP (`:267-308`: CHSA = 0, CFE = 0, DCA = 0, which is the boost converter
  off) and needs no firmware.
- The kernel branch adds revision 0x92 with the register values of `tfa98xx/tfa9891_init.c:32-37`
  less the write of 0x025d to SYS_CTRL: that value differs from the reset value 0x024d only in
  DCA, the boost enable, which the bypass clears again. The registers the driver touches have
  the TFA9890 layout. There is no datasheet for the registers 0x10, 0x22, 0x25 and 0x55.

So no firmware container is needed to make sound, and none of the stock protection exists. A
TFA9891 does start in bypass: both amplifiers lock to the codec's clocks and play (status
register 0xd85f while a stream runs). With the boost off the output swing is limited to the
battery voltage instead of the boosted 9.5 V (NXP's product page of the TFA9891UK).

What stands in for the protection on mainline:

- The amplifiers are off until user space sets "Speaker Amp Switch", and the boot-time mixer
  setup of the Android device tree sets it only when `persist.vendor.cappu.audio.speaker` is 1.
- The machine driver refuses a "DAC1 Playback Volume" above -12 dB and a "STO2 ADC Capture
  Volume" above 0 dB; the setup script sets "DAC1 Playback Volume" to -15 dB.

Not settled: the impedance and the power rating of the speakers, and the gain of the amplifier
in bypass. The worst-case power figures in `tools/hw-tests/audio-test.sh` of this repository
assume 9.5 V peak at digital full scale into 8 ohm. How loud -15 dB is to an ear, and whether
it may be louder, is not known.

## 4. The AFE in mainline

All of this is mainline `sound/soc/mediatek/mt8173/mt8173-afe-pcm.c` unless another file is
named.

- DAIs: front ends "DL1" (playback) and "VUL" (capture), `:530-554`; back end "I2S" (both
  directions, symmetric rate), `:555-575`; "HDMI" and "HDMIO", `:577-609`. All S16_LE, 8 to
  48 kHz.
- The "I2S" back end is I2S1 out and I2S2 in together (AFE_I2S_CON1/CON2, `:197-238`), with
  MCLK = rate x 256 on the `i2s1_m` and `i2s2_m` clocks in its prepare (`:321-340`), low
  jitter, I2S format. mt8173-elm uses the same pins with `mediatek,mclk = <1>` (mainline
  `arch/arm64/boot/dts/mediatek/mt8173-elm.dtsi:141,607-615`).
- The I2S clocks only run while the AFE is runtime-active (`:998-1001`), so the codec has no
  MCLK between streams. Its jack detection runs from its RC clock (0x9000 in RC_CLK_CTRL).
- Routing controls: "O03 I05 Switch" and "O04 I06 Switch" (DL1 -> I2S out), "O09 I03 Switch"
  and "O10 I04 Switch" (I2S in -> VUL), `:611-665`. They are off after reset, and without them
  the PCM devices do not open (mainline `sound/soc/soc-pcm.c:2812-2819`).
- PCM limits: `:154-163`.
- Board device tree: nothing is missing for the AFE itself. Mainline
  `arch/arm64/boot/dts/mediatek/mt8173.dtsi:871-901` has the node enabled with all ten clocks,
  the APLL parents, the audio power domain and the DMA pool (`:324-329`). On the tablet the
  device `11220000.audio-controller` exists with both suppliers bound and
  `waiting_for_supplier` = 0 (2026-11-26). Only the pin mux and the card are board-specific.
- Kernel configuration: the arm64 defconfig has SOUND, SND and SND_SOC as modules and
  `SND_SOC_MT8173` not set. `cappu-spike.config` of this repository builds them in, with
  `SND_SOC_MT8173_CAPPU`, which selects the two codec drivers.

Why a machine driver and not a generic card: the generic cards give a DPCM back end a dummy
CPU DAI (mainline `sound/soc/generic/simple-card.c:273-276`, `audio-graph-card2.c:943-949`), so
the AFE's I2S DAI, which programs the I2S block and the MCLK, would never run; and a DPCM front
end cannot have two CPU DAIs (mainline `sound/soc/soc-pcm.c:2848-2850`).

## 5. Android

The build is LineageOS 24 (Android 17, SDK 37, userdebug, SELinux permissive). Its generic AIDL audio HAL
can drive ALSA. Paths in this section are relative to the LineageOS 24 tree; file names without
a directory are under `hardware/interfaces/audio/aidl/default/`.

- The primary module: StreamPrimary -> StreamAlsaMonoPipe -> the alsa_utils proxy -> tinyalsa
  `pcm_open` (`alsa/StreamAlsaBase.cpp:107-134`, `alsa/UtilsAlsa.cpp:406-426`,
  `system/media/alsa_utils/alsa_device_proxy.c:167-194`).
- Card and device are parsed from the address of the device port, "CARD_%d_DEV_%d", else card
  0, device 0 (`primary/StreamPrimary.cpp:178-194`, `primary/PrimaryMixer.h:27-28`).
- The address comes from the policy XML (`XsdcConversion.cpp:233-238`), except for the built-in
  microphone, where it is overwritten with "bottom" (`:239-240`), which means card 0, device 0
  always. Hence capture is PCM 0 and playback PCM 1 on this card, and the speaker's address in
  the policy is `CARD_0_DEV_1`.
- PCM parameters: rate, channels and format of the mix port; a buffer of 4096 frames (85 ms,
  `ModulePrimary.cpp:152-158`, `include/core-impl/Module.h:223-234`) in 4 periods of 1024
  (`system/media/alsa_utils/alsa_device_profile.c:447-456`, `DEFAULT_PERIOD_COUNT` 4). That is
  inside the AFE's limits.
- Mixer: the HAL only knows "Master Playback Switch/Volume", "Headphone|Headset|PCM Playback
  Volume" and "Capture Switch/Volume" (`alsa/Mixer.cpp:45-53`), and no routes. Of these the
  card has "Headphone Playback Volume" (mainline `sound/soc/codecs/rt5659.c:1484`): the HAL
  would move it if the framework ever calls setHwVolume on the primary stream
  (`primary/StreamPrimary.cpp:275-283`). Not settled: whether it does for a mixed output.
- Modules are created from the policy XML (`main.cpp:79-99`). The policy has to name the three
  modules the HAL's APEX declares (default, r_submix, bluetooth), or audioserver waits for ever
  for the missing one ([bring-up-log.md](bring-up-log.md), "LineageOS 24 with the framework",
  item "Audio policy").
- Other HALs in the tree, not used: `device/generic/goldfish/hals/audio` (HIDL 7.x on tinyalsa,
  specific to the emulator), `hardware/libhardware/modules/audio` (a stub) and `usbaudio`,
  `system/media/audio_route` (the library a routing HAL would use).

What the device tree of this repository (`android/device-xiaomi-cappu_ml/`) does with that:

- `audio/cappu_primary_audio_policy_configuration.xml`: one output ("Speaker", `CARD_0_DEV_1`)
  and the built-in microphone, 48 kHz, stereo, 16 bit in both directions. audioserver resamples
  for clients that ask for something else.
- `audio/cappu-audio-setup.sh`, run from `init.cappu.rc` at boot and again when the speaker
  property changes: every route and level, with tinymix, because the HAL sets none.
- The tinyalsa tools are not in the product by default; `device.mk` adds the vendor variants
  (`tinymix.vendor`, `tinyplay.vendor`, `tinycap.vendor`, `tinypcminfo.vendor`).
- Headphones are switched in the kernel by the jack detection; Android sees one output.

## 6. Measured on the tablet (2026-11-26)

A 1 kHz tone, with the built-in microphone as the meter (`tools/hw-tests/tone-check.py` of this
repository):

| What | At the microphone |
|------|-------------------|
| silence | -98 to -107 dBFS at 1 kHz |
| -40 dBFS over the stock route (stereo DAC, PDM, "stereo 2" ADC filter, AIF3) | nothing |
| -40 dBFS over `IF3 ADC Mux` = `DAC_REF` | -41.7 dBFS |
| the same with `DAC1 Playback Volume` 32 and 64 steps down | -53.6, -65.5 dBFS |
| -30 dBFS, left only / right only | -37.2 / -38.8 dBFS |
| Android (Twelve, media volume 15 of 15), -30 dBFS, setup script at -15 dB | -45.6 dBFS |

- Both amplifiers probe, lock to the codec's clocks and play; left and right play on their
  own.
- A capture of the playback reference returns the tone at the level it was played (-43 dBFS
  RMS).
- Not tried: headphones and the headset microphone, and recording from an Android app.
