# The compiler for the kit: Debian buster has the Miyoo's C library version (glibc 2.28), so what it makes starts on a Miyoo.
FROM debian:buster-slim
RUN printf 'deb http://archive.debian.org/debian buster main\n' > /etc/apt/sources.list \
 && apt-get -o Acquire::Check-Valid-Until=false update -qq \
 && apt-get install -y -qq --no-install-recommends gcc-arm-linux-gnueabihf libc6-dev-armhf-cross > /dev/null \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /w
