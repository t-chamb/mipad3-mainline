#!/system/bin/sh
# Runs on the tablet (root): the display pipeline's registers as they are right now
# (overlay, RDMA, DSI, mutex, mmsys routing), read through /dev/mem. For looking at a
# display that has stopped producing frames. Reads only.
rg() { printf "%s=%s " $2 $(devmem $(printf "0x%x" $(($1 + 0x$2))) 4 2>&1); }
blk() { n=$1; b=$2; shift 2; echo "$n:"; for o in "$@"; do rg $b $o; done; echo; }
blk OVL0 0x1400c000 0 4 8 c 10 14 20 24 2c 30 38 3c 40 44 c0 c8 240 244 248 24c f40
blk RDMA0 0x1400e000 0 4 8 10 14 18 1c 28 30 40 44 f00
blk DSI0 0x1401b000 0 4 8 c 10 14 18 1c 20 24 28 2c 50 54 58 60 64 110 114
blk MUTEX 0x14020000 0 4 20 24 28 2c 30
blk MMSYS 0x14000000 40 44 48 4c 50 54 100 108 110 114 120
blk COLOR0 0x14013000 400 c00 c50 c54
blk UFOE 0x1401a000 0 4 50
blk OD 0x14023000 0 8
blk AAL 0x14015000 0 8 10 30
