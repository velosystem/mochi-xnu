# Mochi

A small 64-bit (x86_64) operating system built on this XNU tree, in the spirit of
PureDarwin. It boots in QEMU from an ext4 root volume to a shell. Everything is
built from source on Linux; no Mac and no macOS binaries are needed.

    mochi-boot.elf  ->  XNU (Mach-O)  ->  ext4 root on virtio-blk  ->  /sbin/launchd  ->  /bin/sh

## Build, run, test

On Ubuntu 24.04, with `flex bison unifdef cmake ninja-build tcsh curl git gcc m4
e2fsprogs python3 make qemu-system-x86`:

    mochi/toolchain/setup.sh                    # once: clang, ld64, migcom, headers -> /opt/mochi-tc
    mochi/build-kernel.sh                       # BUILD/obj/RELEASE_X86_64/kernel
    make -C mochi/boot OUT=../../BUILD/mochi    # BUILD/mochi/mochi-boot.elf
    make -C mochi/userland                      # BUILD/mochi/userland
    mochi/build-rootfs.sh                       # BUILD/mochi/rootfs.img (ext4, 128 MB; replaces it)
    mochi/run.sh                                # console on this terminal; `halt` to stop
    mochi/test.py                               # boots five machines, checks them with e2fsck

The root volume is an ordinary ext4 image, made by `mkfs.ext4`; Linux can mount it.

## Root file system

The root volume has the layout of a Darwin base system. `lost+found` is ext4's own.

    /System/Library    CoreServices/SystemVersion.plist (see `sw_vers`), Kernels/kernel, Extensions, ...
    /Library /Users /Volumes /Applications /cores /opt
    /private           etc, tmp, var; /etc, /tmp and /var are links to these
    /bin /sbin /usr    commands where macOS has them, all links to /usr/libexec/mochibox
    /var/root          home of root
    /dev               devfs, mounted by the kernel

Most of the directories are empty: there are no frameworks, extensions or launchd
jobs. `/System/Library/Kernels/kernel` is a copy; the machine boots the kernel that
QEMU passes to the loader.

## What is where

| Path | |
|---|---|
| `mochi/boot` | Multiboot loader: long mode, loads the Mach-O kernel, builds `boot_args`, memory map and device tree |
| `mochi/userland` | Static Mach-O programs on a small libc: `launchd`, `sh`, `mochibox` (ls, cp, ps, mount...), `selftest` |
| `mochi/rootfs` | Files copied to the root volume as they are |
| `mochi/toolchain` | Cross toolchain, and stand-ins for Apple tools that are not public (`iig`, `xcrun`) |
| `bsd/mochi/ext4` | ext4 driver, read and write |
| `bsd/mochi/virtio_blk.c` | virtio block driver, `/dev/diskN` |
| `iokit/mochi` | Platform expert: processors, interrupts, clock, power off |
| `libkern/mochi` | What XNU expects from the corecrypto, AMFI and Image4 kexts |
| `bsd/pthread/libpthread` | Kernel half of Apple's libpthread-539 (normally a kext), adapted |

## Limits

- **Not secure.** Code signatures are not enforced. The cryptography (hashes, HMAC,
  random numbers) is new code that nobody has reviewed. AES, DES and RSA always
  fail, so nothing that needs them works (IPsec, encrypted swap).
- **ext4 has no journal support.** After a crash or power cut, run `e2fsck` on the
  image. A volume whose journal needs recovery is only mounted read-only. No
  extended attributes, ACLs, quotas or encryption; device nodes, sockets and FIFOs
  cannot be created on it.
- **Not macOS compatible.** There is no dyld and no libSystem: only static programs
  run. No kexts, no DriverKit, no graphics, no network device.
- Tested only in QEMU (q35, software emulation). virtio-blk is polled and power-off
  is QEMU's, so it is not expected to work on real machines.
- `mochi/toolchain/iig.py` generates only what the kernel needs to compile and run.
