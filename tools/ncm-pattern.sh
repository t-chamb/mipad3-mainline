#!/bin/bash
# Which byte patterns can the tablet's USB receiver not take? Sends lone full-size UDP
# datagrams whose payload is one byte value repeated (or a hex string repeated) and
# counts the NCM framing errors the gadget logs for each.
# usage: ncm-pattern.sh [N] PATTERN...      PATTERN = hex bytes, e.g. cc 33 aa ccccccff
W=/mnt/aosp/tmp/work
N=5; case "${1:-}" in [0-9]|[0-9][0-9]) N=$1; shift;; esac
errs() { sudo -n python3 -I -u $W/spike-shell.py --wait 10 --timeout 20 'echo ERRS=$(dmesg | grep -c -e "Bad block" -e "NTH SIGN" -e "Wrong NTB" -e "OUT size")' 2>&1 | grep -a -o '^ERRS=[0-9]*' | tail -1 | cut -d= -f2; }
a=$(errs)
for pat in "$@"; do
  python3 - "$pat" "$N" <<'PY'
import socket, sys, time
pat = bytes.fromhex(sys.argv[1]); n = int(sys.argv[2])
payload = b'\0' * 24 + (pat * (1448 // len(pat) + 1))[:1448]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
for _ in range(n):
    s.sendto(payload, ('10.77.0.2', 9)); time.sleep(0.4)
    s.sendto(b'x' * 24, ('10.77.0.2', 9)); time.sleep(0.8)   # a short transfer flushes the pieces
PY
  b=$(errs); echo "pattern $pat x$N: $((b-a)) error lines"; a=$b
done
