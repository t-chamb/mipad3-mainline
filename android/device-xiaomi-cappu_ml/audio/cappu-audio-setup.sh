#!/vendor/bin/sh
#
# Mixer setup for the Mi Pad 3 sound card (card 0 "cappu"), run once per boot from
# init.cappu.rc and safe to run again by hand. The generic audio HAL opens the PCM
# devices (0 capture, 1 playback, 48 kHz stereo S16) and sets no control at all, so
# every route and level is set here.
#
# Speaker safety. The TFA9891 amplifiers run with their DSP bypassed (mainline tfa989x
# driver): the stock firmware's excursion and temperature protection does not exist.
# What stands in for it: the boost converter stays off (output swing limited to the
# battery voltage), the path to the amplifiers is attenuated by SPK_ATT_DB below, and
# the amplifiers stay switched off altogether unless
#     persist.vendor.cappu.audio.speaker = 1
# Set that property only after the low-level test has shown that the attenuator
# ("STO2 ADC Capture Volume") really scales what the speakers play.

MIX=/vendor/bin/tinymix
TAG=cappu-audio

# Attenuation in front of the amplifiers, in dB below full scale (0 .. 17). The control
# has 0.375 dB steps and 0 dB at 47; the kernel refuses anything above 0 dB.
SPK_ATT_DB=15
SPK_VOL=$((47 - SPK_ATT_DB * 8 / 3))
# Measured on the tablet (2026-11-26): the stock route to the amplifiers (the PDM
# loopback into the "stereo 2" ADC filter) carries nothing on this kernel, the codec's
# DAC_REF tap does, and "DAC1 Playback Volume" (0.375 dB a step, 175 = 0 dB) scales it:
# 32 steps less were 11.9 dB less at the built-in microphone. The kernel refuses values
# above 143 (-12 dB). The headphone output is behind the same control, so its own
# volume makes up for it.
DAC_VOL=$((175 - SPK_ATT_DB * 8 / 3))

# Headphone output gain: 31 is 0 dB, one step is 0.75 dB. 11 is -15 dB.
HP_VOL=31

m() {
    $MIX "$@" > /dev/null 2>&1 || log -t $TAG "tinymix $* failed"
}

i=0
while [ ! -e /dev/snd/controlC0 ]; do
    i=$((i + 1))
    if [ $i -gt 30 ]; then
        log -t $TAG "no sound card (no /dev/snd/controlC0), nothing set"
        exit 1
    fi
    sleep 0.1
done

# The amplifiers are off while anything changes.
m "Speaker Amp Switch" 0

# SoC: playback memory interface DL1 to I2S1 out, I2S2 in to the capture interface VUL
m "O03 I05 Switch" 1
m "O04 I06 Switch" 1
m "O09 I03 Switch" 1
m "O10 I04 Switch" 1

# Codec playback: AIF1 -> DAC1 -> stereo DAC mixer (stock mixer_paths.xml, initial settings)
m "DAC L1 Mux" "IF1 DAC1"
m "DAC R1 Mux" "IF1 DAC1"
m "DAC1 MIXL DAC1 Switch" 1
m "DAC1 MIXR DAC1 Switch" 1
m "Stereo DAC MIXL DAC L1 Switch" 1
m "Stereo DAC MIXR DAC R1 Switch" 1
m "DAC1 Playback Switch" 1 1
m "DAC1 Playback Volume" $DAC_VOL $DAC_VOL

# Speakers: stereo DAC mixer -> PDM -> stereo 2 ADC filter -> AIF3 -> TFA9891 (the stock
# "speaker" path; "Stereo2 ADC MIX Switch" of the stock driver is a fixed route here)
m "STO2 ADC Capture Volume" $SPK_VOL $SPK_VOL
m "STO2 ADC Boost Gain Volume" 0 0
m "STO2 ADC Capture Switch" 1 1
m "PDM L Mux" "Stereo DAC"
m "PDM R Mux" "Stereo DAC"
m "PDM L Playback Switch" 1
m "PDM R Playback Switch" 1
m "IF3 ADC Mux" "DAC_REF"
m "Left Spk Amp Input" "Left"
m "Right Spk Amp Input" "Right"

# Headphones: stereo DAC mixer -> DAC -> headphone amplifier. Powered only while the
# jack detection reports headphones (and the speakers are off for that time).
m "Headphone Playback Volume" $HP_VOL $HP_VOL
m "DAC L1 Source" "Stereo DAC Mixer"
m "DAC R1 Source" "Stereo DAC Mixer"
m "HPO L Playback Switch" 1
m "HPO R Playback Switch" 1

# Built-in microphone: IN3 -> BST3 -> RECMIX1 -> ADC1 -> mono ADC mixers -> AIF2, the
# same signal on both channels. (Stock puts the amplifiers' echo reference on the right
# channel instead; that needs the amplifier DSP.)
m "IN3 Boost Volume" 30
m "RECMIX1L BST3 Switch" 1
m "RECMIX1R BST3 Switch" 1
m "Mono ADC L Mux" "ADC1 L"
m "Mono ADC R Mux" "ADC1 R"
m "Mono ADC L1 Mux" "ADC"
m "Mono ADC R1 Mux" "ADC"
m "Mono ADC MIXL ADC1 Switch" 1
m "Mono ADC MIXR ADC1 Switch" 1
m "Mono ADC MIXL ADC2 Switch" 0
m "Mono ADC MIXR ADC2 Switch" 0
m "Mono ADC Capture Switch" 1 1
m "IF2 ADC Mux" "IF_ADC2"

# Last: the amplifiers, and only when asked for.
if [ "$(getprop persist.vendor.cappu.audio.speaker)" = "1" ]; then
    m "Speaker Amp Switch" 1
    log -t $TAG "routes set, speaker amplifiers enabled at -${SPK_ATT_DB} dB"
else
    log -t $TAG "routes set, speaker amplifiers left off (persist.vendor.cappu.audio.speaker is not 1)"
fi
