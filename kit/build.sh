#!/bin/sh
# kit/build.sh <game folder> [name for the card]: compiles the folder's .c files with the kit and makes build/App/<name>,
# ready to copy onto the card or to run with miyoo-lab. An assets/ folder is copied along. The menu's name is in <folder>/title.
set -e
kit=$(cd "$(dirname "$0")" && pwd)
[ -d "$1" ] || { echo "usage: kit/build.sh <game folder> [name]"; exit 1; }
src=$(cd "$1" && pwd)
name=${2:-$(basename "$src")}
case $name in *[!A-Za-z0-9_-]*|'') echo "the name may have letters, digits, - and _ only"; exit 1 ;; esac
title=$(cat "$src/title" 2>/dev/null || echo "$name")
out=$src/build/App/$name
docker build -q -t miyoo-kit "$kit" > /dev/null
rm -rf "$src/build/App"
mkdir -p "$out"
# shellcheck disable=SC2016
docker run --rm -u "$(id -u):$(id -g)" -v "$kit":/kit:ro -v "$src":/w miyoo-kit sh -c '
    set -e
    arm-linux-gnueabihf-gcc -std=gnu11 -O2 -g -Wall -Wextra -Werror=implicit-function-declaration -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard \
        -funsafe-math-optimizations -DMIYOO -ffunction-sections -Wl,--gc-sections $CFLAGS -I/kit -o /w/build/game.debug /w/*.c /kit/*.c -lm -lpthread -ldl
    arm-linux-gnueabihf-strip -o "/w/build/App/$0/game" /w/build/game.debug
    need=$(arm-linux-gnueabihf-objdump -T "/w/build/App/$0/game" | grep -o "GLIBC_[0-9.]*" | sort -uV | tail -1)
    [ "$(printf "%s\nGLIBC_2.28\n" "$need" | sort -V | tail -1)" = GLIBC_2.28 ] || { echo "needs $need, the Miyoo has 2.28"; exit 1; }' "$name"
cp "$kit/launch.sh" "$out/"
[ -d "$src/assets" ] && cp -R "$src/assets" "$out/"
[ -f "$src/icon.png" ] && cp "$src/icon.png" "$out/" && icon="
  \"icon\": \"/mnt/SDCARD/App/$name/icon.png\","
printf '{\n  "label": "%s",%s\n  "launch": "launch.sh",\n  "description": "%s"\n}\n' "$title" "$icon" "$title" > "$out/config.json"
chmod +x "$out/game" "$out/launch.sh"
echo "made ${out}"
