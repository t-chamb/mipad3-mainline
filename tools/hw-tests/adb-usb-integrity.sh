#!/bin/bash
# Does adb over USB carry data intact? Pushes and pulls whole files of random data with no
# splitting and no retries, compares SHA-256 on both ends, and times each transfer alone
# (the hashing is outside the timing); then many short shell round trips. Written for
# LineageOS 19.1 on the 3.18 kernel, whose adbd (AIO on FunctionFS) garbled about one
# stretch per 50-150 MB before the f_fs fixes.
# usage: adb-usb-integrity.sh [ROUNDS] [MiB]     (default 6 rounds of 256 MiB each way)
#   ANDROID_SERIAL selects the device; without it the one listed as "cappu" on a USB
#   transport is used (never adb over the network, which would not test FunctionFS).
#   KEEP=DIR: a push that arrives damaged is fetched back in a way that does not depend on
#   the bulk path (one MiB at a time, each checked against the tablet's own hash) and kept
#   in DIR with what was sent; adb-corrupt-where.py shows where and how they differ.
set -u
R=${1:-6}; M=${2:-256}
S=${ANDROID_SERIAL:-$(adb devices -l | awk '$2=="device" && / usb:/ && /device:cappu / {print $1}' | head -1)}
[ -n "$S" ] || { echo "no cappu device on a USB transport"; exit 1; }
A="adb -s $S"
T=$(mktemp -d); trap 'rm -rf "$T"; timeout 20 $A shell rm -f /data/local/tmp/adbtest.bin >/dev/null 2>&1' EXIT
bad=0; hung=0; moved=0
say() { echo "$(date +%T) $*"; }
keep() {  # ROUND: the damaged file, fetched back MiB by MiB, each piece checked on both ends
	local d=$KEEP/push-$1 j h want_h; mkdir -p "$d"; cp "$T/up.bin" "$d/sent.bin"; : > "$d/received.bin"
	for j in $(seq 0 $((M - 1))); do
		want_h=$(timeout 30 $A shell "dd if=/data/local/tmp/adbtest.bin bs=1048576 skip=$j count=1 2>/dev/null | sha256sum" | cut -d' ' -f1)
		for try in 1 2 3; do
			timeout 30 $A exec-out "dd if=/data/local/tmp/adbtest.bin bs=1048576 skip=$j count=1 2>/dev/null" > "$d/piece"
			h=$(sha256sum "$d/piece" | cut -d' ' -f1); [ "$h" = "$want_h" ] && break
		done
		[ "$h" = "$want_h" ] || say "  MiB $j could not be fetched intact"
		cat "$d/piece" >> "$d/received.bin"
	done
	rm -f "$d/piece"
	python3 -I "$(dirname "$0")/adb-corrupt-where.py" "$d/sent.bin" "$d/received.bin" | sed 's/^/  /'
}
rate() { echo "scale=1; $M / ($2 - $1)" | bc; }
for i in $(seq 1 "$R"); do
	head -c $((M << 20)) /dev/urandom > "$T/up.bin"; want=$(sha256sum "$T/up.bin" | cut -d' ' -f1)
	t0=$(date +%s.%N)
	if ! timeout 300 $A push "$T/up.bin" /data/local/tmp/adbtest.bin >/dev/null 2>&1; then
		hung=$((hung + 1)); say "push $i: FAILED or timed out"; continue
	fi
	t1=$(date +%s.%N)
	got=$(timeout 120 $A shell sha256sum /data/local/tmp/adbtest.bin 2>/dev/null | cut -d' ' -f1)
	if [ -z "$got" ]; then hung=$((hung + 1)); r="no answer to the hash"
	elif [ "$got" = "$want" ]; then r=ok; moved=$((moved + M))
	else r=CORRUPT; bad=$((bad + 1)); [ -n "${KEEP:-}" ] && keep "$i"; fi
	say "push $i: $M MiB, $(rate $t0 $t1) MiB/s, $r"
	t0=$(date +%s.%N)
	if ! timeout 300 $A pull /data/local/tmp/adbtest.bin "$T/down.bin" >/dev/null 2>&1; then
		hung=$((hung + 1)); say "pull $i: FAILED or timed out"; continue
	fi
	t1=$(date +%s.%N)
	# against what the tablet holds: a damaged push must not count as a damaged pull
	if [ "$(sha256sum "$T/down.bin" | cut -d' ' -f1)" = "$got" ]; then r=ok; moved=$((moved + M))
	else r=CORRUPT; bad=$((bad + 1)); fi
	say "pull $i: $M MiB, $(rate $t0 $t1) MiB/s, $r"
	rm -f "$T/down.bin"
done
n=0; for j in $(seq 1 300); do [ "$(timeout 10 $A shell echo $j 2>/dev/null | tr -d '\r')" = "$j" ] && n=$((n + 1)); done
say "shell round trips: $n of 300 answered correctly"
say "RESULT: $moved MiB moved intact, $bad corrupt, $hung failed or hung, $n/300 round trips"
[ $bad = 0 ] && [ $hung = 0 ] && [ $n = 300 ]
