#!/bin/bash
# Panel status under Android (root adb over the USB network link): power mode, page-0
# register 0xb7 (0x00 with a picture, 0x40 when the panel shows nothing), the panel's
# brightness readout (follows the picture when the panel takes the video), bias voltage
# register, backlight level and wakefulness.
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; P=/sys/bus/mipi-dsi/devices/1401b000.dsi.0
timeout 20 $A shell "cd $P; echo 'r 0a 1' > dcs; a=\$(cat dcs); echo 'w f0 55 aa 52 08 00' > dcs; echo 'r b7 1' > dcs; b=\$(cat dcs); echo 'w f0 55 aa 52 00 00' > dcs; echo 'r 52 1' > dcs; echo 0a=\$a b7=\$b 52=\$(cat dcs) tps=\$(i2cget -y -f 2 0x3e 0) bl=\$(cat /sys/class/backlight/lcd-backlight/brightness) \$(dumpsys power | grep -m1 mWakefulness=)"
