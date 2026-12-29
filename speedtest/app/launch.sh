#!/bin/sh
# Times the Miyoo and writes results.json in this folder. Changes nothing else, and puts the processor's setting back.
cd "$(dirname "$0")" || exit 1
unset LD_PRELOAD
GOV=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
USUAL_GOVERNOR=$(cat $GOV 2>/dev/null)
export USUAL_GOVERNOR
[ -n "$USUAL_GOVERNOR" ] && echo performance > $GOV 2>/dev/null
./speedtest > log.txt 2>&1
code=$?
echo "exit $code" >> log.txt
[ -n "$USUAL_GOVERNOR" ] && echo "$USUAL_GOVERNOR" > $GOV 2>/dev/null
sync
exit $code
