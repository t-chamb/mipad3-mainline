#!/bin/bash
# Leave the running LineageOS 24 through one of its exits and write down where the tablet
# lands, without anybody at the tablet: counts the preloader's passes on USB, and takes
# the tablet to fastboot through the preloader when it passes a third time (a restart
# loop). Prints one line per event and a last line "RESULT: ...".
# usage: exit-test.sh 'COMMANDS RUN ON THE TABLET BEFORE THE EXIT' [EXIT COMMAND, default reboot] [SECONDS, default 200]
: "${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}"
W=/mnt/aosp/tmp/work; N=${ADB_ADDR:-10.77.0.2:5555}; A="adb -s $N"
PRE=$1; EXIT=${2:-reboot}; LIMIT=${3:-200}
say() { echo "$(date +%T) +$((SECONDS-t0))s $*"; }
t0=$SECONDS
out=$(timeout 20 $A shell "$PRE" 2>&1) || { echo "the tablet does not answer on $N"; exit 1; }
[ -n "$out" ] && echo "$out"
timeout 10 $A shell "$EXIT" >/dev/null 2>&1 &
say "sent: $EXIT"
pl=0; in_pl=0; seen_gone=0
while [ $((SECONDS-t0)) -lt $LIMIT ]; do
  u=$(lsusb)
  if echo "$u" | grep -q "0e8d:2000"; then
    [ $in_pl = 0 ] && { pl=$((pl+1)); gap=$((SECONDS-${tpl:-$SECONDS})); tpl=$SECONDS; say "preloader pass $pl"; in_pl=1; }
    if [ $pl -ge 3 ] && [ $gap -ge 30 ]; then
      # Passes more than half a minute apart: LK stops in its crash dump after a watchdog
      # reset and is reset by its own watchdog (2026-11-26), and it reads no fastboot
      # request in that state. A read the preloader refuses makes it reset by software,
      # which LK does not take for a crash: the boot ROM shows for 30 s, then a normal start.
      say "restart loop with $gap s between passes: software reset through the preloader"
      sudo -n python3 -I -u $W/preloader-peek.py 0x40000000 2>&1 | tail -1
      t=$SECONDS; until lsusb | grep -q "0525:a4aa"; do [ $((SECONDS-t)) -gt 90 ] && break; sleep 1; done
      echo "RESULT: LOOP IN LK (now $(lsusb | grep -q "0525:a4aa" && echo "back in LineageOS 24" || echo "NOT back"))"; exit 3
    fi
    if [ $pl -ge 3 ]; then
      say "restart loop: asking the preloader for fastboot"
      sudo -n python3 -I -u $W/preloader-mode.py FASTBOOT 60 2>&1 | tail -1
      t=$SECONDS; until timeout 5 fastboot devices 2>/dev/null | grep -q "$ANDROID_SERIAL"; do [ $((SECONDS-t)) -gt 60 ] && break; sleep 1; done
      echo "RESULT: LOOP (now $(timeout 5 fastboot devices 2>/dev/null | grep -q "$ANDROID_SERIAL" && echo in fastboot || echo NOT in fastboot))"; exit 3
    fi
  else
    in_pl=0
  fi
  echo "$u" | grep -q "0525:a4aa" || seen_gone=1
  if [ $seen_gone = 1 ]; then
    if echo "$u" | grep -q "0525:a4aa"; then
      say "the mainline kernel's gadget is back"
      echo "RESULT: LINEAGE24 after $((SECONDS-t0)) s, $pl preloader pass(es)"; exit 0
    fi
    if timeout 5 fastboot devices 2>/dev/null | grep -q "$ANDROID_SERIAL"; then
      echo "RESULT: FASTBOOT after $((SECONDS-t0)) s, $pl preloader pass(es)"; exit 0
    fi
    if [ "$(timeout 5 adb -s $ANDROID_SERIAL get-state 2>/dev/null)" = device ]; then
      say "adb on USB"
      echo "RESULT: LINEAGE19 after $((SECONDS-t0)) s, $pl preloader pass(es); mode: $(timeout 8 adb -s $ANDROID_SERIAL shell 'getprop ro.bootmode; getprop ro.boot.bootreason; getprop sys.boot_completed' 2>/dev/null | tr '\r\n' '  ')"; exit 0
    fi
  fi
  sleep 0.3
done
echo "RESULT: NOTHING on USB after $LIMIT s ($pl preloader pass(es)): $(lsusb | grep -ciE '0e8d|0525|18d1|2717') matching devices"; exit 2
