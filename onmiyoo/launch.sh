#!/bin/sh
# The Miyoo Lab app: waits for miyoo-lab (on a computer) to send a game, runs it, waits again. B on the waiting screen leaves.
cd "$(dirname "$0")" || exit 1
unset LD_PRELOAD
tmp=/tmp/miyoo-lab
lab=/mnt/SDCARD/MiyooLab
rm -rf "$tmp"; mkdir -p "$tmp" "$lab/out"
echo $$ > "$tmp/pid"
trap 'rm -f "$tmp/pid"' EXIT
trap 'exit 0' TERM INT
gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
old=$(cat $gov 2>/dev/null)
buttons=/sys/class/input/input0/poll # 0 while the script holds a button (main.c); a run that dies must not leave it so
poll=$(cat $buttons 2>/dev/null)
[ "$poll" = 0 ] && poll=10
while ./game wait 2> wait.log && [ -f "$tmp/job" ]; do
    { read -r name; read -r seconds; } < "$tmp/job"
    case $name in ''|*/*|.*) break ;; esac
    rm -f "$tmp/stop" "$lab/out/"*
    ./game run "$lab/App/$name" "$tmp" "$lab/out" "$seconds" 2> run.log
    [ -n "$poll" ] && echo "$poll" > $buttons
    [ -n "$old" ] && echo "$old" > $gov 2>/dev/null
    sync
    rm -f "$tmp/job"
    : > "$tmp/done"
done
