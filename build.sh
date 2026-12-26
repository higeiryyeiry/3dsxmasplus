#!/bin/bash
set -e
# print a sign of life every 30 seconds
( n=0; while sleep 30; do n=$((n+30)); echo "  ...still working (${n}s)"; done ) & HB=$!
trap 'kill $HB 2>/dev/null' EXIT
echo "STEP 1: checking tools"
cd "$(dirname "$0")"; ROOT=$PWD
export PATH="$ROOT/tools:$DEVKITARM/bin:$DEVKITPRO/tools/bin:$DEVKITPRO/portlibs/3ds/bin:$PATH"
get() { # url, file inside zip
  curl -fL "$1" -o tools/dl.zip && unzip -ojq tools/dl.zip "$2" -d tools && rm tools/dl.zip; }
case "$(uname -s)" in MSYS*|MINGW*|CYGWIN*)
  mkdir -p tools
  [ -f tools/makerom.exe ] || get https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-win_x86_64.zip makerom.exe
  [ -f tools/bannertool.exe ] || get https://github.com/Epicpkmn11/bannertool/releases/download/v1.2.2/bannertool.zip windows-x86_64/bannertool.exe ;;
Linux)
  mkdir -p tools
  [ -f tools/makerom ] || get https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-ubuntu_x86_64.zip makerom
  [ -f tools/bannertool ] || get https://github.com/Epicpkmn11/bannertool/releases/download/v1.2.2/bannertool.zip linux-x86_64/bannertool
  chmod +x tools/makerom tools/bannertool ;;
esac
for t in makerom bannertool smdhtool 3dsxtool arm-none-eabi-gcc make; do
  command -v $t >/dev/null || { echo "Missing: $t (see README)"; exit 1; }; done
[ -f romfs/cacert.pem ] || curl -fL https://curl.se/ca/cacert.pem -o romfs/cacert.pem
ARCH="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations"
# FFmpeg cannot build in paths with spaces or brackets, so it uses a short plain path
FF=""
for d in /c/xmas-ffmpeg /tmp/xmas-ffmpeg; do
  if mkdir -p "$d" 2>/dev/null && [ -w "$d" ]; then FF=$d; break; fi
done
[ -n "$FF" ] || { echo "No writable folder for FFmpeg"; exit 1; }
if [ ! -f "$FF/out/lib/libswscale.a" ]; then
  cd "$FF"
echo "STEP 2: getting FFmpeg"
  if [ ! -f ffmpeg-6.1.1/.ok ]; then
    rm -rf ffmpeg-6.1.1; mkdir ffmpeg-6.1.1
    curl -fL --retry 3 --speed-limit 50000 --speed-time 20 -o ffmpeg.tar \
      https://github.com/FFmpeg/FFmpeg/archive/refs/tags/n6.1.1.tar.gz ||
    curl -fL --retry 3 -o ffmpeg.tar https://ffmpeg.org/releases/ffmpeg-6.1.1.tar.xz
    tar xf ffmpeg.tar -C ffmpeg-6.1.1 --strip-components=1
    touch ffmpeg-6.1.1/.ok; rm ffmpeg.tar
  fi
echo "STEP 3: setting up FFmpeg (slow and quiet, can take 30+ minutes)"
  (cd ffmpeg-6.1.1
  ./configure --prefix="$FF/out" --enable-cross-compile --cross-prefix=arm-none-eabi- \
    --host-cc=gcc --arch=arm --cpu=mpcore --target-os=none --extra-cflags="$ARCH -D__3DS__ -I$DEVKITPRO/libctru/include -Wno-error=incompatible-pointer-types -Wno-error=int-conversion" \
    --extra-ldflags="$ARCH -specs=3dsx.specs -L$DEVKITPRO/libctru/lib" --extra-libs="-lctru -lm" --disable-everything --disable-programs --disable-doc \
    --disable-network --disable-pthreads --disable-avdevice --disable-avfilter --disable-postproc \
    --enable-demuxer=mpegts --enable-decoder=h264,aac --enable-parser=h264,aac || { tail -n 30 ffbuild/config.log; exit 1; }
echo "STEP 4: compiling FFmpeg"
  make -j$(nproc) && make install)
  cd "$ROOT"
fi
P=$DEVKITPRO/portlibs/3ds
echo "STEP 5: compiling the app"
arm-none-eabi-gcc $ARCH -O3 -D__3DS__ -I"$FF/out/include" -I$P/include -I$DEVKITPRO/libctru/include \
  source/main.c -o app.elf -specs=3dsx.specs -L"$FF/out/lib" -L$P/lib -L$DEVKITPRO/libctru/lib \
  -lavformat -lavcodec -lswscale -lswresample -lavutil -lcitro2d -lcitro3d \
  $(arm-none-eabi-pkg-config --libs libcurl jansson) -lctru -lm
echo "STEP 6: making the CIA"
smdhtool --create "Christmas Plus" "Unofficial holiday player" "unofficial" meta/icon.png app.smdh
3dsxtool app.elf christmasplus.3dsx --smdh=app.smdh --romfs=romfs
bannertool makebanner -i meta/banner.png -a meta/silence.wav -o app.bnr
makerom -f cia -o christmasplus.cia -elf app.elf -rsf meta/app.rsf -icon app.smdh -banner app.bnr \
  -exefslogo -target t
echo "Done: christmasplus.cia"
