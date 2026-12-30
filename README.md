# Mochi

A small 64-bit (x86_64) operating system built on this XNU tree, in the spirit of
PureDarwin. It boots in QEMU from an ext4 root volume to a shell. The system is
built from source on Linux; no Mac and no macOS binaries are needed.

    mochi-boot.elf  ->  XNU (Mach-O)  ->  ext4 root on virtio-blk  ->  /sbin/launchd  ->  /bin/sh

    mochi:/# sw_vers
    ProductBuildVersion:    1A1
    ProductName:            Mochi
    ProductVersion:         0.1
    mochi:/# mount
    root_device on / (ext4, read-write)
    devfs on /dev (devfs, read-write)

The kernel is xnu-12377.1.9 with small changes. Apple's own README, about building
and debugging XNU in general, is in [doc/xnu.md](doc/xnu.md).

## Build

On Ubuntu 24.04 (x86_64):

    sudo apt install git curl bzip2 make gcc gcc-multilib m4 flex bison unifdef tcsh \
        cmake ninja-build python3 e2fsprogs qemu-system-x86

    # Once: downloads clang, ld64 and Apple's build tools to $MOCHI_TC (default
    # /opt/mochi-tc), which must be writable.
    mochi/toolchain/setup.sh

    mochi/build-kernel.sh                       # BUILD/obj/RELEASE_X86_64/kernel
    make -C mochi/boot OUT=../../BUILD/mochi    # BUILD/mochi/mochi-boot.elf
    make -C mochi/userland                      # BUILD/mochi/userland
    mochi/darwin/build.sh                       # BUILD/darwin/root: dyld and libSystem
    mochi/build-rootfs.sh                       # BUILD/mochi/rootfs.img (ext4, 128 MB; replaces it)

The kernel takes a few minutes the first time. With `ccache` installed, later builds
are faster. `mochi/darwin/build.sh` downloads Apple's sources of dyld and libSystem,
and LLVM's of libc++, the first time. It can be left out: Mochi's own commands are
static, but nothing else will run then.

## Run and test

    mochi/run.sh                # console on this terminal; `halt` to stop
    mochi/test.py               # six boot tests, under a minute on four cores
    mochi/test.py --list        # what they cover

`run.sh` keeps changes in the image. It takes `MEM`, `CPUS`, `CPU`, `IMAGE` and
`QEMU_ARGS` from the environment; Ctrl-A X kills the machine without unmounting.
The tests use new images, and check with `e2fsck` what the ext4 driver wrote.

The root volume is an ordinary ext4 image, made by `mkfs.ext4`; Linux can mount it.

## Programs

`dyld` and `libSystem` are Apple's, of macOS 26.0, built from the published sources.
To compile programs for the system, on Linux:

    mochi/darwin/cc -o hello hello.c            # c++ for C++
    debugfs -w -R 'write hello /usr/local/bin/hello' BUILD/mochi/rootfs.img
    debugfs -w -R 'set_inode_field /usr/local/bin/hello mode 0100755' BUILD/mochi/rootfs.img

x86_64 command-line programs made for macOS run, too, if libSystem and libc++ are
all they need from the system. Tried, as conda-forge ships them: jq, sqlite3,
QuickJS, GNU make and a few of the GNU coreutils.

| In `/usr/lib` | |
|---|---|
| `dyld`, `system/libdyld` | dyld-1323.3. There is no shared cache; libraries are loaded from their files |
| `system/libsystem_{kernel,platform,pthread,c,malloc,m,info,notify,asl,blocks,darwin}`, `libdispatch`, `libmacho`, `libcopyfile`, `libremovefile` | Apple's sources; the list with versions is in `mochi/darwin/build.sh` |
| `libc++.1`, `libc++abi`, `system/libunwind`, `system/libcompiler_rt` | LLVM 21.1.0 |
| `system/libxpc`, `libsystem_trace`, `libsystem_sandbox`, `libcorecrypto`, `libsystem_configuration`, `libsystem_sanitizers` | Small stand-ins (`mochi/darwin/stubs`), as the real ones are not public: XPC and launchd lookups fail, `os_log` messages are dropped, nothing is sandboxed, corecrypto has digests and random numbers only |
| `system/lib{cache,commonCrypto,keymgr,quarantine,system_coreservices,system_dnssd,system_featureflags}` | Empty |

## Root file system

The root volume has the layout of a Darwin base system. `lost+found` is ext4's own.

    /System/Library    CoreServices/SystemVersion.plist (see `sw_vers`), Kernels/kernel, Extensions, ...
    /Library /Users /Volumes /Applications /cores /opt
    /private           etc, tmp, var; /etc, /tmp and /var are links to these
    /bin /sbin /usr    commands mostly where macOS has them, nearly all links to /usr/libexec/mochibox
    /usr/lib           dyld, libSystem.B.dylib, system/, libc++ (see Programs)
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
| `mochi/darwin` | Builds dyld, libSystem and libc++: `build.py` (libraries), `sysroot.py` (SDK), `stubs`, `include` (headers Apple does not publish), `tests` |
| `mochi/rootfs` | Files copied to the root volume as they are |
| `mochi/toolchain` | Cross toolchain, and stand-ins for Apple tools that are not public (`iig`, `xcrun`) |
| `bsd/mochi/ext4` | ext4 driver, read and write |
| `bsd/mochi/virtio_blk.c` | virtio block driver, `/dev/diskN` |
| `iokit/mochi` | Platform expert: processors, interrupts, clock, power off |
| `libkern/mochi` | What XNU expects from the corecrypto, AMFI and Image4 kexts |
| `bsd/pthread/libpthread` | Kernel half of Apple's libpthread-539 (normally a kext), adapted |

## Limits

- **Not secure.** Code signatures are not enforced, by the kernel or by dyld. The cryptography (hashes, HMAC,
  random numbers) is new code that nobody has reviewed. AES, DES and RSA always
  fail, so nothing that needs them works (IPsec, encrypted swap).
- **ext4 has no journal support.** After a crash or power cut, run `e2fsck` on the
  image. A volume whose journal needs recovery is only mounted read-only. No
  extended attributes, ACLs, quotas or encryption; device nodes, sockets and FIFOs
  cannot be created on it.
- **Only partly macOS compatible.** There are no frameworks (CoreFoundation, Security),
  no Objective-C or Swift runtime, and no other libraries of `/usr/lib` (libiconv,
  libz, libncurses...), so most macOS programs do not start. No kexts, no DriverKit,
  no graphics, no network device.
- **No system services.** launchd only starts the shell: no notifyd, syslogd, logd,
  mDNSResponder or opendirectoryd. `getpwnam` and the like read the files in `/etc`;
  there are no DNS lookups.
- Tested only in QEMU (q35, software emulation). virtio-blk is polled and power-off
  is QEMU's, so it is not expected to work on real machines.
- `mochi/toolchain/iig.py` generates only what the kernel needs to compile and run.

## License

XNU and libpthread are Apple's, under the Apple Public Source License 2.0; see
[APPLE_LICENSE](APPLE_LICENSE) and the notices in each file. The sources that
`mochi/darwin/build.sh` downloads have their own licenses: mostly the same one,
Apache 2.0 for libdispatch, and Apache 2.0 with LLVM exceptions for LLVM.
