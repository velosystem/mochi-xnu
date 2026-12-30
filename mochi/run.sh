#!/bin/bash
# Mochi: boots the system in QEMU with the console on this terminal.
#   mochi/run.sh [extra boot arguments...]
# Environment: IMAGE, MEM (MB), CPUS, CPU, QEMU_ARGS. `halt` in the guest
# shuts down cleanly; Ctrl-A X kills the machine without unmounting.
set -euo pipefail
build=$(cd "$(dirname "$0")/.." && pwd)/BUILD
image=${IMAGE:-$build/mochi/rootfs.img}
exec qemu-system-x86_64 -machine q35 -cpu "${CPU:-Penryn}" -smp "${CPUS:-2}" -m "${MEM:-1024}" \
	-nographic -no-reboot \
	-kernel "$build/mochi/mochi-boot.elf" -initrd "$build/obj/${KERNEL_CONFIG:-RELEASE}_X86_64/kernel" \
	-append "serial=3 rd=disk0 $*" \
	-drive "file=$image,format=raw,if=virtio" ${QEMU_ARGS:-}
