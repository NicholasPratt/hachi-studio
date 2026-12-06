# Tools for building the bootable USB image (mkosi) and test-booting it (QEMU with UEFI and
# Secure Boot). From the repository root:
#   docker build -t hachi-usb-builder Linux/usb
# Linux/usb/build.sh uses it.
FROM debian:trixie

# Runs natively on x86-64 or ARM (an Apple Silicon Mac). The image is always x86-64, so its
# GRUB comes from the amd64 architecture; mkosi runs the image's own programs through
# binfmt (Rosetta or QEMU). Under Rosetta mkosi itself can't run: it lacks the new mount API.
RUN dpkg --add-architecture amd64 && apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        mkosi systemd-repart systemd-container apt debian-archive-keyring bubblewrap \
        grub-common grub2-common grub-pc-bin:amd64 grub-efi-amd64-bin:amd64 \
        dosfstools mtools erofs-utils e2fsprogs exfatprogs util-linux fdisk cpio zstd xz-utils kmod \
        qemu-system-x86 qemu-utils ovmf netpbm netcat-openbsd \
    && rm -rf /var/lib/apt/lists/*
