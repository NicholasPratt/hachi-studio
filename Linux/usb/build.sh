#!/bin/sh
# Builds the Hachi Studio USB drive image, build-usb/hachi-studio-usb.img. Run from the
# repository root on any machine with Docker (on a Mac: Colima or Docker Desktop; on Apple
# Silicon with x86-64 emulation, e.g. `colima start --vz-rosetta`):
#   Linux/usb/build.sh
# Then write the image to a USB drive (8 GB or more) with balenaEtcher or Raspberry Pi
# Imager ("Use custom"). Everything on the drive is replaced.
#
#   SKIP_APP=1  reuse the app already built, rebuilding only the image
#   TEST=1      boot the finished image in QEMU (UEFI, Secure Boot on) and screenshot it
set -eu

OUT=build-usb
mkdir -p "$OUT"

# The app is x86-64 like the drive; the image builder runs natively.
docker build -q --platform linux/amd64 -t hachi-linux Linux >/dev/null
docker build -q -t hachi-usb-builder Linux/usb >/dev/null

# 1. Hachi Studio itself, built in the same Debian 13 the drive runs (build files are kept in a
#    Docker volume, as Linux/build.sh does).
if [ "${SKIP_APP:-0}" != 1 ]; then
    docker run --rm --platform linux/amd64 -v "$PWD":/src -v hachi-build:/build -w /src \
        -e BUILD_DIR=/build/release -e RUN_TESTS=0 hachi-linux Linux/build.sh
fi

# 2. The image. mkosi needs a privileged container to build file systems; its workspace and
#    package cache stay in a Docker volume.
docker run --rm --privileged \
    -v "$PWD":/src -v hachi-build:/build:ro -v hachi-usb-work:/work -w /src/Linux/usb \
    hachi-usb-builder sh -euc '
        rm -rf /work/app && mkdir -p /work/app/opt/hachi-studio /work/out /work/cache /work/tmp
        cp "/build/release/HachiStudio_artefacts/Release/Hachi Studio" /work/app/opt/hachi-studio/hachi-studio
        mkosi --force \
            --extra-tree=/work/app \
            --workspace-directory=/work/tmp \
            --package-cache-directory=/work/cache \
            --output-directory=/work/out \
            build
        cp /work/out/hachi-studio-usb.raw /src/'"$OUT"'/hachi-studio-usb.img
    '
ls -lh "$OUT/hachi-studio-usb.img"

if [ "${TEST:-0}" = 1 ]; then
    Linux/usb/test-boot.sh "$OUT/hachi-studio-usb.img"
fi
