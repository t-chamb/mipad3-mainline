#!/bin/bash
# Test sequence for the Mi Pad 3 sound card, lowest level first, run on the host and
# driving the tablet over adb.
# Written from the sources before the card first played, so the expectations in it are
# predictions; what was measured is in docs/bring-up-log.md ("The rest of the hardware",
# Audio).
# Run one step at a time and read its output:
#     ./audio-test.sh <step>          steps: see the list at the bottom (./audio-test.sh)
#
# Stage K (k0..k9) wants a kernel with the sound card (the machine driver mt8173-cappu
# and nxp,tfa9891, both in the kernel branch) under an Android image from before it:
# the old audio policy has no PCM device for the speaker, so the HAL asks for card 0
# device 0 playback, which this card does not have, and leaves the card alone. Nothing
# but these commands touches the mixer. The command line has oops=panic. This LK has no
# "fastboot boot": the image goes into the recovery slot (docs/bring-up-log.md, "First
# boot results (2026-11-21)").
# Stage A (a1..a4) wants the Android image with the card's audio policy (device tree,
# audio/). The tones come from gen-tones.py.
#
# Speaker safety, for every step: the amplifiers run without their protection DSP.
#   - only the supplied 1 kHz tones (never music, sweeps, noise or anything below 300 Hz),
#   - never louder than tone-1k-m20dBFS.wav with all volume controls at or below 0 dB,
#   - "STO2 ADC Boost Gain Volume" stays 0, "Speaker Amp Switch" goes back to 0 after
#     every speaker step (the steps do that), and a tone that sounds distorted, buzzes
#     or is much louder than a quiet phone ringtone means: stop (Ctrl-C, then "off").
#
# TOOLS: where tinymix/tinyplay/tinycap/tinypcminfo are on the tablet. Stage K: build
# them in the LineageOS tree (m tinymix tinyplay tinycap tinypcminfo) and let step k0
# push them; they need /system/lib64/libtinyalsa.so, which k0 checks. Stage A: /vendor/bin.
# SERIAL: the adb device (default 10.77.0.2:5555). ANDROID_PRODUCT_OUT: the product
# directory of the LineageOS build; the default is its path on the machine this was
# written on.
set -u
ADB="adb -s ${SERIAL:-10.77.0.2:5555}"
HERE=$(cd "$(dirname "$0")" && pwd)
T=${TOOLS:-/data/local/tmp/audio}
OUT=${ANDROID_PRODUCT_OUT:-/mnt/aosp/lineage-24.0/out/target/product/cappu_ml}
CARD=0
PCM_PLAY=1
PCM_CAP=0

sh_() { $ADB shell "$@"; }
mix() { sh_ "$T/tinymix -D $CARD '$1' $2" > /dev/null || echo "  !! tinymix '$1' $2 failed"; }
get() { sh_ "$T/tinymix -D $CARD '$1'"; }
expect() { echo "  EXPECT: $*"; }
fail() { echo "  IF NOT: $*"; }
play() { sh_ "$T/tinyplay $T/$1 -D $CARD -d $PCM_PLAY"; }

amps_off() { mix "Speaker Amp Switch" 0; }

routes_soc() {		# DL1 -> I2S1 out, I2S2 in -> VUL
	mix "O03 I05 Switch" 1; mix "O04 I06 Switch" 1
	mix "O09 I03 Switch" 1; mix "O10 I04 Switch" 1
}
routes_dac() {		# AIF1 -> DAC1 -> stereo DAC mixer, all at 0 dB
	mix "DAC L1 Mux" "'IF1 DAC1'"; mix "DAC R1 Mux" "'IF1 DAC1'"
	mix "DAC1 MIXL DAC1 Switch" 1; mix "DAC1 MIXR DAC1 Switch" 1
	mix "Stereo DAC MIXL DAC L1 Switch" 1; mix "Stereo DAC MIXR DAC R1 Switch" 1
	mix "DAC1 Playback Switch" "1 1"; mix "DAC1 Playback Volume" "175 175"
}
routes_spk_stock() {	# stereo DAC mixer -> PDM -> stereo 2 ADC filter -> AIF3 -> amplifiers
	mix "STO2 ADC Boost Gain Volume" "0 0"; mix "STO2 ADC Capture Switch" "1 1"
	mix "STO2 ADC Capture Volume" "${1:-47} ${1:-47}"	# 47 = 0 dB, 31 = -6 dB, 15 = -12 dB, 7 = -15 dB
	mix "PDM L Mux" "'Stereo DAC'"; mix "PDM R Mux" "'Stereo DAC'"
	mix "PDM L Playback Switch" 1; mix "PDM R Playback Switch" 1
	mix "IF3 ADC Mux" "'Stereo2_ADC_L/R'"
	mix "Left Spk Amp Input" Left; mix "Right Spk Amp Input" Right
}
amp_status() {		# register 0 of both amplifiers through regmap's debugfs (read only)
	sh_ 'for d in /sys/kernel/debug/regmap/*-0034 /sys/kernel/debug/regmap/*-0037; do echo "$d: $(cat $d/registers 2>&1)"; done'
	echo "  status bits (vendor tfa9891_tfafieldnames.h): 0x0002 PLLS pll locked, 0x0040 CLKS clocks ok,"
	echo "  0x4000 AMPS amplifier on, 0x1000 SWS switching; 0x0004 OTDS / 0x0020 OCDS read 1 when there is NO"
	echo "  over-temperature / over-current event (UNVERIFIED polarity: compare with the idle value from k2)"
}

case "${1:-}" in
k0)	echo "== k0: tools and tones onto the tablet (writes only under $T)"
	sh_ "mkdir -p $T"
	for f in tinymix tinyplay tinycap tinypcminfo; do
		[ -f "$OUT/system/bin/$f" ] && $ADB push "$OUT/system/bin/$f" "$T/" || echo "  !! $OUT/system/bin/$f missing: m $f"
	done
	$ADB push "$HERE"/tone-1k-*.wav "$T/"
	sh_ "chmod 755 $T/tiny*; ls -l /system/lib64/libtinyalsa.so; $T/tinymix -D $CARD 2>&1 | head -3"
	expect "/system/lib64/libtinyalsa.so exists; tinymix prints 'Mixer name: ...' and 'Number of controls: <n>'"
	fail "'library \"libtinyalsa.so\" not found': push $OUT/system/lib64/libtinyalsa.so to $T and export LD_LIBRARY_PATH=$T in the adb shell"
	fail "'Failed to open mixer': no card 0, go to k1"
	;;
k1)	echo "== k1: drivers bound, card registered (read only)"
	sh_ 'dmesg | grep -i -E "afe|rt5659|tfa989x|cappu|asoc|11220000|-001b|-0034|-0037" | tail -40'
	expect "'mt8173-afe-pcm 11220000.audio-controller: MT8173 AFE driver initialized.' (mt8173-afe-pcm.c:1156)"
	expect "harmless: 'tfa989x <bus>-0034: supply vddd not found, using dummy regulator' (also -0037)"
	fail "'tfa989x ...: invalid revision number, expected 0x92, got 0x80|0x12|0x97': the chip is a TFA9890|9895|9897; change the two compatibles in the DTS to nxp,tfa9890|tfa9895|tfa9897 (already supported), report anything else"
	fail "'rt5659 ...: Device with ID register <x> is not rt5659' or I2C timeouts on this bus: codec power/reset (GPIO33/34/35); check that the TUSB320 (<bus>-0047) still answers"
	fail "'ASoC: Failed to add route ...' / 'ASoC: no source|sink widget found for ...': a widget name in mt8173-cappu.c does not exist; send the line back"
	sh_ 'cat /proc/asound/cards; echo ---; cat /proc/asound/pcm; echo ---; cat /proc/asound/card0/id; ls /dev/snd'
	expect "' 0 [cappu          ]: cappu - cappu'"
	expect "'00-00: Capture (*) :  : capture 1' and '00-01: Playback (*) :  : playback 1' (PCM 0 capture, PCM 1 playback)"
	expect "/dev/snd: controlC0 pcmC0D0c pcmC0D1p timer"
	sh_ 'for a in 001b 0034 0037 0047; do for d in /sys/bus/i2c/devices/*-$a; do echo "$d -> $(readlink $d/driver 2>/dev/null | sed "s|.*/||")"; done; done; ls /sys/bus/platform/drivers/mt8173-cappu/ /sys/bus/platform/drivers/mt8173-afe-pcm/ 2>&1'
	expect "-001b -> rt5659, -0034 and -0037 -> tfa989x, -0047 as before; 'sound' under mt8173-cappu, '11220000.audio-controller' under mt8173-afe-pcm"
	fail "no card and no error: 'cat /sys/kernel/debug/devices_deferred' names what the card is waiting for (normally a codec that did not bind)"
	sh_ 'grep -i -E "afe|rt5659" /proc/interrupts; grep -B1 -A6 -i "Headset Jack" /proc/bus/input/devices'
	expect "an 'Afe_ISR_Handle' line and an 'rt5659' line (pinctrl EINT 36); an input device 'cappu Headset Jack' with SW= set"
	;;
k2)	echo "== k2: controls and safe defaults (read only)"
	sh_ "$T/tinymix -D $CARD | head -2"
	for c in "Speaker Amp Switch" "Speaker Switch" "Headphone Switch" "STO2 ADC Capture Volume" "STO2 ADC Boost Gain Volume" \
		 "IF3 ADC Mux" "PDM L Playback Switch" "Left Spk Amp Input" "Right Spk Amp Input" "O03 I05 Switch" \
		 "DAC1 Playback Volume" "Headphone Playback Volume" "IN3 Boost Volume" "Headphone Jack" "Headset Mic Jack"; do
		echo "  $(get "$c" 2>&1 | tr '\n' ' ')"
	done
	expect "'Speaker Amp Switch: Off' (the amplifiers cannot come on by themselves), 'Speaker Switch: On', 'O03 I05 Switch: Off'"
	expect "'STO2 ADC Capture Volume: 47 47 (dsrange 0->47)': 0 dB, and the kernel limit took (without it the range ends at 127)"
	expect "'STO2 ADC Boost Gain Volume: 0 0 (dsrange 0->3)', 'IF3 ADC Mux: IF_ADC1 IF_ADC2 >DAC_REF Stereo2_ADC_L/R' (reset value), both 'Amp Input: >Left Right'"
	expect "'Headphone Jack: Off' with nothing plugged in"
	fail "'Invalid mixer control: Left Spk Amp Input': the amplifier prefixes differ; list them with: tinymix -D 0 | grep -i -E 'amp|spk'"
	echo "-- amplifier status at rest (both should read the same):"; amp_status
	;;
k3)	echo "== k3: playback into nothing: SoC memory interface, clocks and interrupt; amplifiers OFF, no sound expected"
	amps_off; routes_soc; routes_dac
	( sleep 2; echo "-- while playing:"; sh_ "cat /proc/asound/card0/pcm${PCM_PLAY}p/sub0/status; cat /proc/asound/card0/pcm${PCM_PLAY}p/sub0/hw_params; grep -i afe /proc/interrupts" ) &
	play tone-1k-m40dBFS.wav; wait
	expect "'Playing sample: 2 ch, 48000 hz, 16 bit 768000 bytes', back at the prompt after 4 s, silence"
	expect "status 'state: RUNNING' with hw_ptr > 0; hw_params 'rate: 48000', 'channels: 2', 'format: S16_LE'; the Afe_ISR_Handle count goes up between runs"
	fail "'Unable to open PCM device 1 (cannot open device 1 for card 0: Invalid argument)' and in dmesg 'ASoC: no backend DAIs enabled for Playback': the O03/O04 switches did not take"
	fail "'cannot set hw params: Invalid argument': not 48 kHz stereo S16 (the card takes nothing else)"
	fail "tinyplay never returns, hw_ptr stays 0, no AFE interrupts: the AFE gets no clock (APLL / audio power domain); Ctrl-C and send dmesg"
	sh_ 'dmesg | tail -15'
	;;
k4)	echo "== k4: FIRST SOUND. Stock speaker path, 1 kHz at -40 dBFS, attenuator at 0 dB: faint tone from both speakers"
	amps_off; routes_soc; routes_dac; routes_spk_stock 47
	mix "Speaker Amp Switch" 1
	( sleep 2; echo "-- while playing:"; amp_status ) &
	play tone-1k-m40dBFS.wav; wait
	amps_off
	expect "a faint, clean 1 kHz tone for 4 s from both speakers (worst case about 0.6 mW into 8 ohm; hold the tablet near an ear in a quiet room)"
	expect "amplifier status while playing: PLLS and CLKS set and AMPS set in both, different from the k2 value"
	fail "silence, PLLS/CLKS clear: no bit clock from the codec's AIF3. Read /sys/kernel/debug/regmap/*-001b/registers: 00c1 must have bit 15 (AIF3 pins as I2S), 0072 bit 15 clear (AIF3 clock provider), 0061 bit 13 set (I2S3 power) while playing"
	fail "silence, PLLS/CLKS set, AMPS clear: the amplifier refuses to start in bypass (this is the TFA9891-specific unknown); send both status values"
	fail "silence, PLLS/CLKS/AMPS set: no data on AIF3 through the stock path; run k4b (DAC_REF) to tell a routing problem from an amplifier one"
	fail "which DAPM widgets were on: grep -l ': On' /sys/kernel/debug/asoc/cappu/*/dapm/* while playing"
	;;
k4b)	echo "== k4b: ONLY IF k4 WAS SILENT. Same tone through the codec's DAC_REF path (mainline's own route)"
	echo "   No attenuator is known to act on this path: the level is whatever the file has. -40 dBFS only."
	amps_off; routes_soc; routes_dac; routes_spk_stock 47
	mix "IF3 ADC Mux" DAC_REF
	mix "Speaker Amp Switch" 1
	( sleep 2; echo "-- while playing:"; amp_status ) &
	play tone-1k-m40dBFS.wav; wait
	amps_off
	mix "IF3 ADC Mux" "'Stereo2_ADC_L/R'"
	expect "the faint tone: then the amplifiers and AIF3 work and the stock PDM loopback is what is missing (report; do not go on to Android with this path, it has no verified attenuator)"
	;;
k5)	echo "== k5: the attenuator. Same -40 dBFS tone at 0, -6 and -12 dB of 'STO2 ADC Capture Volume'"
	amps_off; routes_soc; routes_dac
	for v in 47 31 15; do
		routes_spk_stock $v; mix "Speaker Amp Switch" 1
		echo "-- STO2 ADC Capture Volume $v ($(( (v - 47) * 3 / 8 )) dB)"; play tone-1k-m40dBFS.wav; amps_off
	done
	expect "each run clearly quieter than the one before (6 dB steps); the last one barely audible"
	fail "all three equally loud: this control does not scale the amplifier path. Then nothing limits what Android would play: do NOT set persist.vendor.cappu.audio.speaker, report"
	;;
k6)	echo "== k6: left and right, 1 kHz at -30 dBFS, attenuator at 0 dB"
	amps_off; routes_soc; routes_dac; routes_spk_stock 47; mix "Speaker Amp Switch" 1
	echo "-- left channel only";  play tone-1k-m30dBFS-left.wav
	echo "-- right channel only"; play tone-1k-m30dBFS-right.wav
	amps_off
	expect "first tone from one speaker only, second from the other one (which side is 'left' in which orientation: note it; 0x34 is 'left' in the stock firmware container)"
	fail "both speakers both times: the 'Amp Input' controls are not Left/Right; swapped: exchange the two phandles of mediatek,speaker-amps in the DTS"
	;;
k7)	echo "== k7: loudest tone of the plan, -20 dBFS at 0 dB, both speakers (worst case about 56 mW into 8 ohm)"
	amps_off; routes_soc; routes_dac; routes_spk_stock 47; mix "Speaker Amp Switch" 1
	play tone-1k-m20dBFS.wav
	amps_off
	expect "a clean tone at about the level of a quiet ringtone; no buzz, no distortion"
	;;
k8)	echo "== k8: headphones. PLUG THEM IN NOW, but do not wear them for the first tone"
	amps_off; routes_soc; routes_dac
	mix "Headphone Playback Volume" "11 11"		# -15 dB (31 = 0 dB, 0.75 dB a step)
	mix "DAC L1 Source" "'Stereo DAC Mixer'"; mix "DAC R1 Source" "'Stereo DAC Mixer'"
	mix "HPO L Playback Switch" 1; mix "HPO R Playback Switch" 1
	echo "  $(get 'Headphone Jack' | tr '\n' ' ')  $(get 'Headset Mic Jack' | tr '\n' ' ')  $(get 'Speaker Switch' | tr '\n' ' ')"
	expect "'Headphone Jack: On' ('Headset Mic Jack: On' too for a headset with microphone), 'Speaker Switch: Off' (the kernel mutes the speakers while headphones are in)"
	fail "'Headphone Jack: Off' with headphones in: no jack interrupt. 'grep rt5659 /proc/interrupts' before and after plugging; the codec's GPIO1 -> GPIO36 and its JD3 input are what the stock driver uses"
	play tone-1k-m40dBFS.wav
	echo "-- left only, then right only, -30 dBFS"; play tone-1k-m30dBFS-left.wav; play tone-1k-m30dBFS-right.wav
	expect "the tone in the headphones (first run very quiet), then left, then right; a soft click when the headphone amplifier powers up is normal"
	echo "-- unplug, then: ./audio-test.sh k2   ('Headphone Jack: Off', 'Speaker Switch: On' again)"
	;;
k9)	echo "== k9: built-in microphone, 4 s of capture; speak or tap near the microphone"
	routes_soc
	mix "IN3 Boost Volume" 30
	mix "RECMIX1L BST3 Switch" 1; mix "RECMIX1R BST3 Switch" 1
	mix "Mono ADC L Mux" "'ADC1 L'"; mix "Mono ADC R Mux" "'ADC1 R'"
	mix "Mono ADC L1 Mux" ADC; mix "Mono ADC R1 Mux" ADC
	mix "Mono ADC MIXL ADC1 Switch" 1; mix "Mono ADC MIXR ADC1 Switch" 1
	mix "Mono ADC MIXL ADC2 Switch" 0; mix "Mono ADC MIXR ADC2 Switch" 0
	mix "Mono ADC Capture Switch" "1 1"; mix "IF2 ADC Mux" IF_ADC2
	sh_ "$T/tinycap $T/mic.wav -D $CARD -d $PCM_CAP -c 2 -r 48000 -b 16 -T 4"
	$ADB pull "$T/mic.wav" "$HERE/mic.wav" && python3 -I "$HERE/wav-level.py" "$HERE/mic.wav"
	expect "'Capturing sample: 2 ch, 48000 hz, 16 bit' and 'Captured 192000 frames'; both channels well above the silence floor while speaking (roughly -45 .. -10 dBFS RMS), about the same level, no clipping"
	fail "both channels exactly 0: no data on AIF2 (GPIO6/7/12 pin mux, 'IF2 ADC Mux') ; a constant value or pure hiss that ignores sound: the microphone is not on IN3 or has no bias (MICBIAS2)"
	fail "'Unable to open PCM device' + 'no backend DAIs enabled for Capture': the O09/O10 switches"
	;;
off)	echo "== off: amplifiers off, stop anything playing"
	sh_ "pkill tinyplay; pkill tinycap; true"; amps_off; echo "  $(get 'Speaker Amp Switch' | tr '\n' ' ')"
	;;
a1)	echo "== a1: Android image with the card's audio policy, speakers still disabled (read only, plus whatever you play)"
	sh_ 'getprop persist.vendor.cappu.audio.speaker; logcat -d -s cappu-audio:* | tail -5; logcat -d | grep -E "proxy_open|AHAL_Stream|pcm_is_ready" | tail -10'
	expect "property empty; 'cappu-audio: routes set, speaker amplifiers left off (...)'; no 'tinymix ... failed' lines"
	fail "'init: Could not start service vendor.cappu-audio-setup ... no domain transition': the sepolicy part of 0005 is not in the image"
	echo "-- now play something in Android (Settings > Sound > a ringtone preview) and run this step again:"
	sh_ "cat /proc/asound/card0/pcm${PCM_PLAY}p/sub0/status | head -3"
	expect "'proxy_open(card:0 device:1 PCM_OUT)' without a 'pcm_is_ready() failed' after it; 'state: RUNNING' while it plays; no sound (amplifiers off)"
	fail "'proxy_open(card:0 device:0 PCM_OUT)': the old primary policy file is still the one in /vendor/etc (the speaker has no address)"
	;;
a2)	echo "== a2: ENABLE THE SPEAKERS under Android. Only after k5 showed that the attenuator works."
	echo "   Media volume to the lowest step first. The setup script puts the path at -15 dB."
	read -r -p "   k5 passed and media volume is low? type yes: " ok; [ "$ok" = yes ] || exit 1
	sh_ 'setprop persist.vendor.cappu.audio.speaker 1; sleep 1; logcat -d -s cappu-audio:* | tail -2'
	TOOLS=/vendor/bin; T=/vendor/bin
	echo "  $(get 'Speaker Amp Switch' | tr '\n' ' ')  $(get 'STO2 ADC Capture Volume' | tr '\n' ' ')"
	expect "'routes set, speaker amplifiers enabled at -15 dB'; 'Speaker Amp Switch: On'; 'STO2 ADC Capture Volume: 7 7'; Android sounds from both speakers, quiet at full media volume"
	echo "   back off at any time: adb shell setprop persist.vendor.cappu.audio.speaker 0"
	;;
a3)	echo "== a3: headphones under Android: plug in while something plays"
	T=/vendor/bin
	echo "  $(get 'Headphone Jack' | tr '\n' ' ')  $(get 'Speaker Switch' | tr '\n' ' ')"
	expect "sound moves to the headphones and back on unplugging; Android itself does not know (same volume slider, no headphone icon)"
	;;
a4)	echo "== a4: microphone under Android: record with any recorder app, then"
	sh_ 'logcat -d | grep -E "proxy_open|pcm_is_ready" | tail -4'
	expect "'proxy_open(card:0 device:0 PCM_IN)' without an error; the recording has the voice on both channels"
	;;
*)	sed -n 's/^\([a-z0-9]*\))\techo "== \(.*\)"$/  \2/p' "$0"
	;;
esac
