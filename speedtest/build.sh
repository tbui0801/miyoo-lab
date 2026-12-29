#!/bin/sh
# Makes build/App/MiyooSpeedTest, to copy into App on the card.
set -e
cd "$(dirname "$0")"
docker build -q --target arm -t miyoo-lab-arm .. > /dev/null
out=build/App/MiyooSpeedTest
mkdir -p $out
cp app/launch.sh app/config.json $out/
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/w -w /w miyoo-lab-arm arm-linux-gnueabihf-gcc -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Werror \
  -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -o $out/speedtest speedtest.c -lpthread
chmod +x $out/launch.sh $out/speedtest
echo "made speedtest/$out"
