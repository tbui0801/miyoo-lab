# miyoo-lab: a Miyoo Mini's userland in a container. No ROMs, no Miyoo or Onion files.
# 1. Debian buster has the Miyoo's C library version (glibc 2.28): the ARM libraries are built here.
FROM debian:buster AS arm
RUN printf 'deb http://archive.debian.org/debian buster main\ndeb http://archive.debian.org/debian-security buster/updates main\n' > /etc/apt/sources.list \
 && apt-get -o Acquire::Check-Valid-Until=false update -qq \
 && apt-get install -y -qq --no-install-recommends gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf libc6-dev-armhf-cross gcc libc6-dev make curl ca-certificates > /dev/null 2>&1
WORKDIR /b
RUN curl -sSfLO https://www.libsdl.org/release/SDL-1.2.15.tar.gz \
 && echo "d6d316a793e5e348155f0dd93b979798933fb98aa1edebcc108829d6474aad00  SDL-1.2.15.tar.gz" | sha256sum -c - \
 && tar xzf SDL-1.2.15.tar.gz
COPY src/lab.h src/sdl_video.c src/sdl_audio.c ./
# SDL's placeholder drivers become the lab's screen, buttons and sound; whatever SDL_VIDEODRIVER / SDL_AUDIODRIVER a
# port's launch.sh asks for (mmiyoo, dsp ...), it gets these.
RUN cp lab.h SDL-1.2.15/include/ && cp sdl_video.c SDL-1.2.15/src/video/dummy/SDL_nullvideo.c \
 && cp sdl_audio.c SDL-1.2.15/src/audio/dummy/SDL_dummyaudio.c \
 && printf '/* in SDL_nullvideo.c */\n' > SDL-1.2.15/src/video/dummy/SDL_nullevents.c \
 && cd SDL-1.2.15 \
 && sed -i 's/SDL_strcasecmp(bootstrap\[i\]->name, driver_name) == 0/driver_name != NULL/' src/video/SDL_video.c src/audio/SDL_audio.c \
 && ./configure --build=x86_64-linux-gnu --host=arm-linux-gnueabihf --prefix=/usr CC=arm-linux-gnueabihf-gcc CFLAGS="-O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4" \
      --disable-static --disable-oss --disable-alsa --disable-esd --disable-pulseaudio --disable-arts --disable-nas --disable-diskaudio \
      --disable-video-x11 --disable-video-fbcon --disable-video-directfb --disable-video-aalib --disable-video-caca --disable-video-opengl \
      --disable-joystick --disable-cdrom --disable-input-events --disable-input-tslib --disable-assembly --disable-rpath > /dev/null \
 && make -j2 > /dev/null 2>&1 && make install DESTDIR=/sdl > /dev/null
COPY src/lab.c src/execarm.c ./
RUN mkdir -p /sysroot/lib /sysroot/usr/lib /sysroot/etc /sysroot/dev /native \
 && cp -a /usr/arm-linux-gnueabihf/lib/*.so* /sysroot/lib/ && cp -a /sdl/usr/lib/*.so* /sysroot/usr/lib/ \
 && arm-linux-gnueabihf-gcc -O2 -Wall -Werror -shared -fPIC -o /sysroot/usr/lib/liblab.so lab.c -ldl -lpthread \
 && echo /usr/lib/liblab.so > /sysroot/etc/ld.so.preload \
 && gcc -O2 -Wall -shared -fPIC -o /native/execarm.so execarm.c -ldl
# the instruction counter (--count), a qemu plugin; its header is not in Debian's qemu package
COPY src/count.c src/speed.h src/lab.h ./
RUN curl -sSfLO https://raw.githubusercontent.com/qemu/qemu/v7.2.0/include/qemu/qemu-plugin.h \
 && echo "19f277b037d05a8bcb5069f2f81a465d177208e5903048a915c56627d4c3748e  qemu-plugin.h" | sha256sum -c - \
 && gcc -O2 -Wall -Werror -shared -fPIC -I. -o /native/count.so count.c
COPY tests/hello.c ./
RUN arm-linux-gnueabihf-gcc -O2 -Wall -I/sdl/usr/include/SDL -o /native/hello hello.c -L/sdl/usr/lib -lSDL -Wl,-rpath-link,/sysroot/usr/lib

# 2. What runs: the port's own launch.sh, natively; the ARM programs it starts, in qemu.
FROM debian:bookworm-slim
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends qemu-user procps binutils-arm-linux-gnueabihf python3 >/dev/null && rm -rf /var/lib/apt/lists/*
COPY --from=arm /sysroot /sysroot
COPY --from=arm /native /opt/lab
COPY src/inside.py /opt/lab/inside.py
RUN echo /opt/lab/execarm.so > /etc/ld.so.preload && mkdir -p /mnt/SDCARD /customer/app /lab
ENTRYPOINT ["python3", "/opt/lab/inside.py"]
