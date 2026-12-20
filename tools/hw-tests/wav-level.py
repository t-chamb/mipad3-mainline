#!/usr/bin/env python3
"""Per-channel level of a 16-bit WAV file (for the microphone test, step k9).

Prints peak and RMS in dBFS for each channel, the DC offset, and for each half-second
the RMS, so that speech or tapping shows up against the silence floor.
Usage: python3 -I wav-level.py mic.wav
"""
import math, struct, sys, wave

def db(v):
    return '%6.1f dBFS' % (20 * math.log10(v / 32768)) if v > 0 else '  -inf dBFS'

w = wave.open(sys.argv[1])
ch, rate, n = w.getnchannels(), w.getframerate(), w.getnframes()
if w.getsampwidth() != 2:
    sys.exit('not a 16-bit file')
s = struct.unpack('<%dh' % (ch * n), w.readframes(n))
print('%s: %d Hz, %d channels, %d frames (%.1f s)' % (sys.argv[1], rate, ch, n, n / rate))
for c in range(ch):
    x = s[c::ch]
    if not x:
        print('channel %d: no data' % c); continue
    dc = sum(x) / len(x)
    rms = math.sqrt(sum((v - dc) ** 2 for v in x) / len(x))
    peak = max(abs(v) for v in x)
    clipped = sum(1 for v in x if abs(v) >= 32767)
    print('channel %d: peak %s  rms %s  dc %+.0f  clipped samples %d  distinct values %d'
          % (c, db(peak), db(rms), dc, clipped, len(set(x))))
    step = rate // 2
    parts = []
    for i in range(0, len(x) - step + 1, step):
        seg = x[i:i + step]
        m = sum(seg) / len(seg)
        parts.append(db(math.sqrt(sum((v - m) ** 2 for v in seg) / len(seg))).strip())
    print('  rms per 0.5 s: ' + '  '.join(parts))
