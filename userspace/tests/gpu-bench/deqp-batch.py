#!/usr/bin/env python3
"""deqp-batch.py DEQP_DIR CASELIST RESULTS.tsv [TIMEOUT_S]

Runs deqp-vk (in DEQP_DIR, with its data beside it) over the tests named in CASELIST and
writes "test<TAB>status" lines to RESULTS.tsv. A crash or a hang costs one test, not the
run: the test that was under way is recorded as Crash or Timeout and the rest goes on.
Tests already in RESULTS.tsv are skipped, so an interrupted run can be continued.

The driver is whatever the environment selects (VK_DRIVER_FILES and friends).
DEQP_BIN names another test binary in DEQP_DIR (default ./deqp-vk, e.g. ./deqp-gles3), and
DEQP_ARGS adds options to its command line (split at spaces).
"""
import os
import re
import subprocess
import sys
import time

deqp_dir, caselist, results_path = sys.argv[1:4]
timeout_s = int(sys.argv[4]) if len(sys.argv) > 4 else 120
binary = os.environ.get("DEQP_BIN", "./deqp-vk")
extra_args = os.environ.get("DEQP_ARGS", "").split()

cases = [l.strip() for l in open(caselist) if l.strip()]
done = {}
if os.path.exists(results_path):
    for l in open(results_path):
        name, _, status = l.rstrip("\n").partition("\t")
        done[name] = status
remaining = [c for c in cases if c not in done]
out = open(results_path, "a", buffering=1)
qpa = os.path.join(deqp_dir, "batch.qpa")
tmp_list = os.path.join(deqp_dir, "batch-cases.txt")

begin_re = re.compile(r"^#beginTestCaseResult (\S+)")
status_re = re.compile(r'<Result StatusCode="([A-Za-z]+)"')


def parse(path):
    """(finished, running): [(name, status)] and the test with no result yet, if any."""
    finished, current = [], None
    try:
        with open(path, errors="replace") as f:
            for line in f:
                m = begin_re.match(line)
                if m:
                    current = m.group(1)
                    continue
                m = status_re.search(line)
                if m and current:
                    finished.append((current, m.group(1)))
                    current = None
    except FileNotFoundError:
        pass
    return finished, current


start = time.time()
while remaining:
    with open(tmp_list, "w") as f:
        f.write("\n".join(remaining) + "\n")
    if os.path.exists(qpa):
        os.unlink(qpa)
    proc = subprocess.Popen(
        [binary, "--deqp-caselist-file=" + tmp_list, "--deqp-log-filename=" + qpa,
         "--deqp-log-images=disable", "--deqp-log-shader-sources=disable", "--deqp-log-flush=enable",
         "--deqp-shadercache=disable"] + extra_args,
        cwd=deqp_dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    seen, last_progress, hung = 0, time.time(), False
    while proc.poll() is None:
        time.sleep(2)
        finished, _ = parse(qpa)
        if len(finished) != seen:
            seen, last_progress = len(finished), time.time()
        elif time.time() - last_progress > timeout_s:
            hung = True
            proc.kill()
            proc.wait()
    finished, running = parse(qpa)
    for name, status in finished:
        out.write(f"{name}\t{status}\n")
        done[name] = status
    if running and running not in done:
        status = "Timeout" if hung else "Crash"
        out.write(f"{running}\t{status}\n")
        done[running] = status
    before = len(remaining)
    remaining = [c for c in remaining if c not in done]
    if len(remaining) == before:  # nothing moved: do not spin on a binary that cannot start
        print(f"{binary} made no progress (exit {proc.returncode}); stopping", file=sys.stderr)
        sys.exit(1)
    print(f"{len(done)}/{len(cases)} done, {time.time() - start:.0f} s", file=sys.stderr, flush=True)

counts = {}
for c in cases:
    counts[done.get(c, "Missing")] = counts.get(done.get(c, "Missing"), 0) + 1
print(" ".join(f"{k}={v}" for k, v in sorted(counts.items())))
