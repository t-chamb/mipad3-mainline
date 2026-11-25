#!/usr/bin/env python3
"""Stage breakdown of HWUI frames from `dumpsys gfxinfo PKG framestats` (read on stdin).

Prints, per stage, the median and 90th percentile in milliseconds over the frames in the
PROFILEDATA block, so that a slow UI shows where its time goes: the UI thread, the
render thread's drawing, the buffer queue, or the wait for the display.
"""
import statistics
import sys

rows, cols, on = [], None, False
for line in sys.stdin:
    line = line.strip()
    if line == '---PROFILEDATA---':
        on = not on
        continue
    if not on or not line:
        continue
    f = line.rstrip(',').split(',')
    if f[0] == 'Flags':
        cols = f
    elif cols and len(f) >= len(cols) and f[0] == '0':
        rows.append(dict(zip(cols, map(int, f[:len(cols)]))))
if not rows:
    sys.exit('no frames')


def stage(name, a, b):
    v = [(r[b] - r[a]) / 1e6 for r in rows if r.get(a) and r.get(b) and r[b] >= r[a]]
    if v:
        v.sort()
        print('  %-34s median %7.1f   90%% %7.1f   (%d frames)' %
              (name, statistics.median(v), v[int(len(v) * 0.9) - 1 if len(v) > 1 else 0], len(v)))


def dur(name, c):
    v = sorted(r[c] / 1e6 for r in rows if c in r)
    if v:
        print('  %-34s median %7.1f   90%% %7.1f' % (name, statistics.median(v), v[int(len(v) * 0.9) - 1 if len(v) > 1 else 0]))


print('%d frames' % len(rows))
stage('vsync -> input handling', 'IntendedVsync', 'HandleInputStart')
stage('input + animation + layout', 'HandleInputStart', 'DrawStart')
stage('UI thread draw (record)', 'DrawStart', 'SyncQueued')
stage('wait for render thread', 'SyncQueued', 'SyncStart')
stage('sync', 'SyncStart', 'IssueDrawCommandsStart')
stage('render thread draw', 'IssueDrawCommandsStart', 'SwapBuffers')
stage('swap buffers', 'SwapBuffers', 'SwapBuffersCompleted')
dur('  of which dequeueBuffer', 'DequeueBufferDuration')
dur('  of which queueBuffer', 'QueueBufferDuration')
stage('total (vsync -> frame completed)', 'IntendedVsync', 'FrameCompleted')
stage('frame completed -> on display', 'FrameCompleted', 'DisplayPresentTime')
t = sorted(r['IntendedVsync'] for r in rows)
if len(t) > 2:
    gaps = sorted((b - a) / 1e6 for a, b in zip(t, t[1:]) if b > a)
    print('  %-34s median %7.1f   90%% %7.1f' % ('interval between frames', statistics.median(gaps), gaps[int(len(gaps) * 0.9) - 1]))
