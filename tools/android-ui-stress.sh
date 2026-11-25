#!/system/bin/sh
# Runs on the tablet: keeps the interface busy the way a person does (open Settings,
# scroll, search, another app, Home, recents, notification shade, a web page, now and
# then screen off and on) until /data/local/tmp/ui-stress-stop exists or a hang or
# stall capture has been taken. Logs a line every 10 rounds.
i=0; rm -f /data/local/tmp/ui-stress-stop
stop() { [ -e /data/local/tmp/ui-stress-stop ] || ls -d /data/local/tmp/stall-2* /data/local/tmp/hang-2* >/dev/null 2>&1; }
sw() { input swipe $1 $2 $3 $4 ${5:-180}; }
while ! stop; do
	am start -n com.android.settings/.Settings >/dev/null 2>&1; sleep 1
	for n in 1 2 3; do sw 280 1500 280 500; sw 280 500 280 1500; done
	sw 1000 1500 1000 500; sw 1000 500 1000 1500
	am start -a android.settings.APP_SEARCH_SETTINGS >/dev/null 2>&1; sleep 1.5
	am start -n com.google.android.marvin.talkback/com.android.talkback.TalkBackPreferencesActivity >/dev/null 2>&1; sleep 1.5
	sw 760 1500 760 500; sw 760 500 760 1500
	input keyevent KEYCODE_HOME; sleep 1
	sw 400 1000 1200 1000; sw 1200 1000 400 1000
	cmd statusbar expand-notifications; sleep 1; cmd statusbar expand-settings; sleep 1; cmd statusbar collapse; sleep 0.5
	input keyevent KEYCODE_APP_SWITCH; sleep 1.5; input keyevent KEYCODE_HOME; sleep 0.7
	if [ $((i % 3)) = 0 ]; then
		am start -a android.intent.action.VIEW -d https://www.wikipedia.org -p org.lineageos.jelly >/dev/null 2>&1; sleep 4
		sw 760 1500 760 500 300; sw 760 500 760 1500 300
		input keyevent KEYCODE_HOME; sleep 1
	fi
	if [ $((i % 12)) = 11 ]; then
		input keyevent KEYCODE_SLEEP; sleep 2; input keyevent KEYCODE_WAKEUP; sleep 1; wm dismiss-keyguard; sleep 1
	fi
	i=$((i + 1)); [ $((i % 10)) = 0 ] && echo "$(date +%T) $i rounds"
done
echo "$(date +%T) stopped after $i rounds"
