#!/bin/sh
# Starts the game. What it writes stays in this folder: log.txt, and saves/ for your progress.
cd "$(dirname "$0")" || exit 1
export HOME="$PWD"
# Sound goes through the system's sound server, by way of libpadsp.so. Without it a game is silent.
unset LD_PRELOAD
if pgrep audioserver > /dev/null 2>&1; then
    for p in /mnt/SDCARD/miyoo/lib/libpadsp.so /customer/lib/libpadsp.so; do
        [ -f "$p" ] && export LD_PRELOAD="$p" && break
    done
fi
export SDL_AUDIODRIVER=dsp
export LD_LIBRARY_PATH="$PWD/lib:/mnt/SDCARD/miyoo/lib:/customer/lib:/config/lib:$LD_LIBRARY_PATH"
# Both cores at full speed while it runs, and the old setting back afterwards.
gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
old=$(cat $gov 2>/dev/null)
[ -n "$old" ] && echo performance > $gov 2>/dev/null
one=/sys/devices/system/cpu/cpu1/online
[ "$(cat $one 2>/dev/null)" = 0 ] && echo 1 > $one 2>/dev/null
[ -f log.txt ] && mv -f log.txt log-old.txt
./game > log.txt 2>&1
code=$?
echo "exit $code" >> log.txt
[ -n "$old" ] && echo "$old" > $gov 2>/dev/null
sync
exit $code
