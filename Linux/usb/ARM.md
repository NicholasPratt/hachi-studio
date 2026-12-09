# An ARM USB drive: Raspberry Pi and Chromebooks

Research notes, December 2026. Nothing here is built yet. This covers what it would take to make
the Hachi Studio USB drive (see `build.sh` and `mkosi.conf` in this folder) run on 64-bit ARM
machines: Raspberry Pi 4 and 5, and ARM Chromebooks.

## Summary

- **The app is ready for ARM.** There is no x86-specific code, and every library it needs is in
  Debian 13 for arm64.
- **The work is in how the drive boots.** Raspberry Pi and ARM Chromebooks boot in completely
  different ways, and neither uses UEFI or GRUB as the x86 drive does. That means two images
  sharing one ARM system, not one drive for both.
- **Raspberry Pi:** straightforward. A few days, mostly testing on real hardware.
- **ARM Chromebooks:** a larger job that depends on the model, and needs Developer Mode.
- **Most Chromebooks are x86** and can already boot the existing drive (see below).

## The app

- No SSE/AVX code anywhere in `Source/` or `ThirdParty/` (CloudSeed, KR-106). JUCE and Tracktion
  Engine already build for 64-bit ARM, using NEON where they vectorise.
- Every package in `Linux/Dockerfile` and in `mkosi.conf`'s library list exists for arm64 in
  Debian 13 (trixie), including LAME and mpg123.
- The build machine is an Apple Silicon Mac, so the ARM build runs natively in Docker. It is faster
  than the current x86 build, which runs under emulation. The change is
  `--platform linux/arm64` in place of `linux/amd64` in `build.sh`.
- x86 VST3 plugins cannot load on ARM. The drive ships without plugins, so this only matters if
  that changes.

## Shared by both ARM images

The ARM images can keep everything that does not concern booting:

- the read-only, compressed (erofs) system partition with `systemd.volatile=overlay`
- the HACHI songs partition made on first boot (`setup-data`)
- the X session, Openbox config, automatic login and power-off handling
- `--appliance` mode in the app

Changes to the package list:

- Remove the x86-only packages: `linux-image-amd64`, `shim-signed`, `grub-efi-amd64-*`,
  `grub-pc-bin`, `intel-microcode`, `amd64-microcode`, and the Intel, AMD and NVIDIA graphics and
  sound firmware.
- Add `libgl1-mesa-dri` so Xorg can use the GPU (glamor). Optional: JUCE draws in software
  anyway.

Two things to check:

- **Which screen device Xorg uses.** On the Pi 5, and on ARM Chromebooks, the display controller
  and the 3D GPU are separate DRM devices (`/dev/dri/card0` and `card1`). Which number each gets
  can vary from boot to boot, and Xorg's modesetting driver opens `card0` by default, so it can
  pick the GPU, which has no screen, and fail. The usual fix is a file in
  `/etc/X11/xorg.conf.d/` with an `OutputClass` that matches the display driver (vc4 on the Pi)
  and sets `PrimaryGPU`. Confirm on real hardware with `ls -l /dev/dri/by-path/` and the Xorg log.
- **Low-latency kernel settings.** `preempt=full` only works if the kernel was built with
  `CONFIG_PREEMPT_DYNAMIC`. Check this for whichever ARM kernel is used. `threadirqs` is fine.

## Raspberry Pi 4 and 5

### How it boots

The Pi's own firmware (in an EEPROM on the board) finds a FAT partition and reads `config.txt`,
`cmdline.txt`, the kernel and the device-tree files from it. There is no GRUB and no UEFI.

- The Pi 5 boots from USB out of the box. The Pi 4 does with a bootloader EEPROM from late 2020 or
  later.
- Both read GPT-partitioned drives.
- The Pi 4 also needs the firmware files (`start4.elf`, `fixup4.dat`) on the boot partition. The
  Pi 5 keeps its firmware in the EEPROM.

### Changes to the image

- **Partitions (`mkosi.repart/`):** drop `00-bios.conf`. Replace the ESP with a FAT boot partition
  holding the Pi firmware, `config.txt`, `cmdline.txt`, kernels, device trees and overlays.
- **Kernel command line:** the current one (`root=PARTUUID ro systemd.volatile=overlay
  preempt=full threadirqs quiet ...`) moves into `cmdline.txt`.
- **Kernel: use Raspberry Pi's, not Debian's.** Debian ships only mainline kernels. As of the
  latest material found, support for the Pi 5's RP1 I/O chip, which runs its USB ports, was still
  being upstreamed. Without it the Pi 5 has no USB, and so no USB audio interface. Raspberry Pi
  OS is now based on Debian 13, so add `archive.raspberrypi.com` as an extra package source in
  mkosi and install:
  - `linux-image-rpi-v8` (Pi 4) and `linux-image-rpi-2712` (Pi 5)
  - `raspi-firmware`

  One image can carry both kernels and boot both models.
- **Xorg:** add the `PrimaryGPU` file described above.

### Audio

- The Pi 5 has no headphone jack. The Pi 4's is low quality.
- In practice that means a class-compliant USB audio interface (the Scarlett 18i8 should work) or
  HDMI audio.

### Performance: the main unknown

A Pi 5 (Cortex-A76, 2.4 GHz) is several times slower than a desktop PC, and JUCE's software
drawing of a full-screen window takes a real share of it. Before calling the Pi supported:

- profile how many tracks, effects and synths run without dropouts
- recommend 1080p screens; 4K will be slow
- recommend 4 GB of RAM or more
- the Pi 4 may only be marginal

### Testing

QEMU cannot realistically emulate a Pi booting from USB. The system and app can still be tested
in QEMU's generic ARM machine (`virt`) with UEFI firmware (AAVMF), which catches problems in the
system and the app but not in booting. Booting itself needs a real Pi 5 and Pi 4.

## Chromebooks

### x86 Chromebooks: already possible

Most Chromebooks have Intel or AMD processors. On those, the existing x86 drive can boot:

1. Put the Chromebook in Developer Mode.
2. Install MrChromebox's RW_LEGACY firmware, then press Ctrl+L at startup. Or install his full
   UEFI firmware, after which the drive boots like it would on a PC.

This needs documentation, not a new build. Built-in audio on x86 Chromebooks often needs extra
setup under Linux, so a USB interface is the dependable route.

### ARM Chromebooks (MediaTek, Qualcomm)

- **Developer Mode is required.** Switching wipes the device and shows a warning screen on every
  boot. The user then runs `crossystem dev_boot_usb=1` and presses Ctrl+U at startup to boot from
  USB. Managed school and work Chromebooks usually block Developer Mode. MrChromebox's firmware
  does not exist for ARM, so this is the only route.
- **A different image format.** The Chromebook bootloader (depthcharge) does not use GRUB. It
  loads a signed kernel package from a ChromeOS kernel partition on a GPT disk: a FIT image
  containing the kernel, device trees, initramfs and command line, signed with the developer keys
  and flagged bootable with `cgpt`. Debian has a package for building these,
  `depthcharge-tools` (`mkdepthcharge`, `depthchargectl`). One package can carry device trees for
  several boards.
- **Support varies by model.** Mainline Linux supports Qualcomm SC7180/SC7280 ("trogdor",
  "herobrine") and MediaTek MT8183 ("kukui") best. Newer MediaTek chips are patchier, and Debian's
  arm64 kernel has not always enabled MediaTek support. Expect to build a custom kernel and to
  support a short list of models that have actually been tested.
- **Built-in audio** often needs per-model configuration (ALSA UCM, SOF firmware) and sometimes
  does not work. A USB interface avoids that.
- **Testing** needs at least one physical device for each chip family claimed.

### Without Developer Mode: ChromeOS's Linux environment

ChromeOS's built-in Linux environment (Crostini) runs Debian apps on ARM and x86 Chromebooks, and
USB audio devices can be passed through to it in ChromeOS settings. An arm64 `.deb` or AppImage of
Hachi Studio would reach Chromebooks with no wipe or reboot. The trade-offs: higher audio latency,
it is not "the stick is the computer", and managed Chromebooks may block it too.

## Suggested order

1. **ARM app build** in Docker on the Mac, with the test suite running. Small.
2. **Pi image:** a new `Linux/usb-rpi/` (or an arm64 profile of this folder) with the Raspberry Pi
   kernel and firmware, a FAT boot partition and the Xorg `PrimaryGPU` file. Test on a real Pi 5,
   then a Pi 4. A few days, mostly hardware testing.
3. **x86 Chromebook instructions** for the existing drive. Documentation only.
4. **ARM Chromebook image**, only if there is demand: `depthcharge-tools`, a custom kernel and one
   or two target boards. Weeks, open-ended.
5. **Optional:** an arm64 `.deb` for ChromeOS's Linux environment, the low-effort way onto
   Chromebooks.

## Open questions

- Has RP1 support (USB in particular) reached a mainline kernel in Debian by now? If so, Debian's
  own kernel may work on the Pi 5 and the Raspberry Pi package source would not be needed.
- Does the Raspberry Pi kernel have `CONFIG_PREEMPT_DYNAMIC`, so `preempt=full` works?
- How much does Hachi Studio actually run on a Pi 5 before dropouts?
- Which ARM Chromebook models, if any, are worth supporting?

## Sources

- [Debian on downstream kernel (Pi 5 and RP1 status)](https://hankb.github.io/MkDocs-blog/tech/Debian_on_downstream_kernel.01)
- [debian-devel: Debian's Pi 5 support depends on mainline](https://lists.debian.org/debian-devel/2025/05/msg00256.html)
- [RP1 USB device-tree patch](https://lists.infradead.org/pipermail/linux-arm-kernel/2025-August/1056790.html)
- [openSUSE: Raspberry Pi 5 support](https://news.opensuse.org/2025/11/04/raspberrypi5-opensuse/)
- [balena forum: RP1 USB 3 on a mainline kernel](https://forums.balena.io/t/usb3-0-on-rapsberry-pi-compute-module-5/378209)
- [depthcharge-tools README](https://github.com/alpernebbi/depthcharge-tools/blob/master/README.rst)
- [depthchargectl manual (Debian trixie)](https://dyn.manpages.debian.org/trixie/depthcharge-tools/depthchargectl.1)
- [Debian wiki: ASUS C201 (Developer Mode, dev_boot_usb)](https://wiki.debian.org/InstallingDebianOn/Asus/C201)
- [debian-arm: MediaTek support in Debian's kernel](https://lists.debian.org/debian-arm/2023/04/msg00010.html)
- [Gentoo wiki: bootable media for depthcharge devices](https://wiki.gentoo.org/wiki/Create_bootable_media_for_depthcharge_based_devices)
- [Linux kernel docs: Chromebook boot flow](https://docs.kernel.org/7.0/arch/arm/google/chromebook-boot-flow.html)
- [DietPi forum: Pi 5 Xorg and card0/card1](https://dietpi.com/forum/t/raspberry-pi-5-xorg-issues-chromium-autostart-cannot-run-in-framebuffer-mode/19963)
- [Arch Linux ARM forum: Pi 5 Xorg fix (99-v3d.conf)](https://archlinuxarm.org/forum/viewtopic.php?f=65&p=72364&t=16827)
- [modesetting(4) manual](https://manpages.debian.org/experimental/xserver-xorg-core/modesetting.4.en.html)
