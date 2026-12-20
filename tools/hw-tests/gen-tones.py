#!/usr/bin/env python3
"""Generate the test tones for the Mi Pad 3 speaker bring-up.

48 kHz, stereo, 16 bit little endian WAV (the only format the card takes), 1 kHz sine
with a 50 ms fade at both ends, 4 seconds. The level is in the file, not in a mixer
control, so that the first sound does not depend on any control being effective:

  tone-1k-m40dBFS.wav        both channels, -40 dBFS   first sound
  tone-1k-m30dBFS.wav        both channels, -30 dBFS
  tone-1k-m20dBFS.wav        both channels, -20 dBFS   loudest tone of the whole plan
  tone-1k-m30dBFS-left.wav   left channel only  (right is digital silence)
  tone-1k-m30dBFS-right.wav  right channel only

1 kHz on purpose: no low-frequency content, which is what over-drives the excursion of
a small speaker when no protection algorithm runs.
Usage: python3 -I gen-tones.py [output directory]
"""
import math, struct, sys, wave

RATE, SECONDS, FREQ, FADE = 48000, 4, 1000, 0.05

def tone(path, dbfs, left=True, right=True):
    amp = 32767 * 10 ** (dbfs / 20)
    n = RATE * SECONDS
    fade = int(RATE * FADE)
    frames = bytearray()
    for i in range(n):
        g = min(1.0, i / fade, (n - 1 - i) / fade)
        s = int(round(amp * g * math.sin(2 * math.pi * FREQ * i / RATE)))
        frames += struct.pack('<hh', s if left else 0, s if right else 0)
    with wave.open(path, 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(RATE)
        w.writeframes(bytes(frames))
    print('%s  peak %d (%.1f dBFS)' % (path, int(round(amp)), dbfs))

out = sys.argv[1] if len(sys.argv) > 1 else '.'
tone(out + '/tone-1k-m40dBFS.wav', -40)
tone(out + '/tone-1k-m30dBFS.wav', -30)
tone(out + '/tone-1k-m20dBFS.wav', -20)
tone(out + '/tone-1k-m30dBFS-left.wav', -30, right=False)
tone(out + '/tone-1k-m30dBFS-right.wav', -30, left=False)
