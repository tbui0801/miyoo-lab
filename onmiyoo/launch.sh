#!/bin/sh
# The Miyoo Lab app: waits for miyoo-lab (on a computer) to send a game, runs it, waits again. B on the waiting screen leaves.
cd "$(dirname "$0")" || exit 1
unset LD_PRELOAD
tmp=/tmp/miyoo-lab
lab=/mnt/SDCARD/MiyooLab
rm -rf "$tmp"; mkdir -p "$tmp" "$lab/out"
echo $$ > "$tmp/pid"
trap 'exit 0' TERM INT HUP
gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
old=$(cat $gov 2>/dev/null)
buttons=/sys/class/input/input0/poll # 0 while the script holds a button (main.c); a run that dies must not leave it so
poll=$(cat $buttons 2>/dev/null)
[ "$poll" = 0 ] && poll=10
usual() { # the settings a run may have changed
    [ -n "$poll" ] && echo "$poll" > $buttons
    [ -n "$old" ] && echo "$old" > $gov 2>/dev/null
}
trap 'usual; rm -f "$tmp/pid" "$tmp/job"' EXIT
failed=0
while :; do
    stay=; [ -f stay ] && stay=stay # miyoo-lab real setup --stay
    if ! ./game wait $stay 2> wait.log; then
        failed=$((failed + 1))
        [ -n "$stay" ] && [ $failed -lt 10 ] || break
        sleep 3
        continue
    fi
    failed=0
    [ -f "$tmp/job" ] || break
    { read -r name; read -r seconds; } < "$tmp/job"
    case $name in ''|*/*|.*) break ;; esac
    rm -f "$tmp/stop" "$lab/out/"*
    ./game run "$lab/App/$name" "$tmp" "$lab/out" "$seconds" 2> run.log
    # a port whose launch.sh sends the output to a log.txt of its own
    own=$lab/App/$name/log.txt
    [ ! -s "$lab/out/log.txt" ] && [ "$own" -nt "$tmp/job" ] && cp "$own" "$lab/out/log.txt"
    usual
    sync
    rm -f "$tmp/job"
    : > "$tmp/done"
done
