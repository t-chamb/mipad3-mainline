#!/system/bin/sh
# Runs on the tablet with the display asleep: drive the panel supply enables by hand and
# watch the TPS65132's voltage registers. GPIO8 = ENP, GPIO13 = ENN, GPIO71 = 1.8 V.
t() { cut -d" " -f1 /proc/uptime; }
rd() { echo "$(t) $1: $(i2cget -y -f 2 0x3e 0 2>&1 | tail -1 | cut -c1-30) / $(i2cget -y -f 2 0x3e 1 2>&1 | tail -1 | cut -c1-30)"; }
enp() { [ $1 = 1 ] && devmem 0x10005404 4 0x100 || devmem 0x10005408 4 0x100; }
enn() { [ $1 = 1 ] && devmem 0x10005404 4 0x2000 || devmem 0x10005408 4 0x2000; }
v18() { [ $1 = 1 ] && devmem 0x10005444 4 0x80 || devmem 0x10005448 4 0x80; }
rd "as left (ENP hi, ENN lo, 1.8V off)"
v18 1; usleep 20000; rd "1.8V on"
enp 0; usleep 500000; rd "ENP lo 0.5 s"
enp 1; rd "ENP hi"; rd "ENP hi again"
i2cset -y -f 2 0x3e 0 0x10 b; rd "reg0 := 0x10"
enn 1; rd "ENN hi"
i2cset -y -f 2 0x3e 1 0x10 b; rd "reg1 := 0x10"
enn 0; usleep 300000; rd "ENN lo 0.3 s"; enn 1; rd "ENN hi again"
enp 0; usleep 300000; rd "ENP lo 0.3 s (ENN hi)"; enp 1; rd "ENP hi again"
i2cset -y -f 2 0x3e 0 0x10 b; i2cset -y -f 2 0x3e 1 0x10 b; rd "both := 0x10"
enn 0; enp 0; usleep 300000; rd "both lo 0.3 s"; enp 1; rd "ENP hi"; enn 1; rd "ENN hi"
i2cset -y -f 2 0x3e 0 0x10 b; i2cset -y -f 2 0x3e 1 0x10 b; rd "both := 0x10"
enn 0; enp 0; v18 0; sleep 6; rd "all off 6 s"
v18 1; rd "1.8V on, EN lo"; enp 1; rd "ENP hi"; rd "again"; rd "again"
enn 0; enp 0; v18 0; echo done
