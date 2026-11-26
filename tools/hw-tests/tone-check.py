#!/usr/bin/env python3
# Level of a capture, per channel: overall RMS and the 1 kHz component (Goertzel), in dBFS.
# usage: tone-check.py FILE.wav [FREQ]
import sys, wave, struct, math
w = wave.open(sys.argv[1], 'rb'); f0 = float(sys.argv[2]) if len(sys.argv) > 2 else 1000.0
n, ch, rate = w.getnframes(), w.getnchannels(), w.getframerate()
d = struct.unpack('<%dh' % (n * ch), w.readframes(n))
skip = rate // 2                       # the first half second: power-up clicks
for c in range(ch):
    x = d[c::ch][skip:]
    if not x: print('ch%d: empty' % c); continue
    mean = sum(x) / len(x); x = [v - mean for v in x]
    rms = math.sqrt(sum(v * v for v in x) / len(x)) / 32768
    k = 2 * math.cos(2 * math.pi * f0 / rate); s1 = s2 = 0.0
    for v in x: s1, s2 = v + k * s1 - s2, s1
    amp = math.sqrt(max(s1 * s1 + s2 * s2 - k * s1 * s2, 0)) * 2 / len(x) / 32768 / math.sqrt(2)
    db = lambda a: 20 * math.log10(a) if a > 0 else -999
    print('ch%d: %d frames, dc %.0f, rms %.1f dBFS, %g Hz component %.1f dBFS, peak %d' % (c, len(x), mean, db(rms), f0, db(amp), max(abs(v) for v in x)))
