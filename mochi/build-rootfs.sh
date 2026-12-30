#!/bin/bash
# Mochi: builds the userland and an ext4 image with the root file system.
#   mochi/build-rootfs.sh [image] [size] [extra mkfs.ext4 options...]
# No root access and no loop device are needed: mkfs.ext4 -d fills the image.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
top=$(dirname "$here")
image=${1:-$top/BUILD/mochi/rootfs.img}
size=${2:-128M}
shift $(($# < 2 ? $# : 2))
export PATH=$PATH:/usr/sbin:/sbin

make -s -C "$here/userland" OUT="$top/BUILD/mochi/userland" >/dev/null
bin=$top/BUILD/mochi/userland

root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
# The layout of a Darwin base system. /etc, /tmp and /var are links into /private.
mkdir -p "$root"/{Applications,Library,System,Users/Shared,Volumes,bin,cores,dev,opt,sbin} \
    "$root"/Library/{Caches,Extensions,Frameworks,LaunchAgents,LaunchDaemons,Logs,Preferences} \
    "$root"/System/Library/{CoreServices,Extensions,Frameworks,Kernels,LaunchAgents,LaunchDaemons,PrivateFrameworks} \
    "$root"/private/{etc,tmp} "$root"/private/var/{at,db,empty,folders,log,mail,root,run,spool,tmp,vm} \
    "$root"/usr/{bin,include,lib,libexec,local/bin,sbin,share}
for name in etc tmp var; do ln -s "private/$name" "$root/$name"; done

install -m 755 "$bin/launchd" "$root/sbin/launchd"
install -m 755 "$bin/sh" "$root/bin/sh"
install -m 755 "$bin"/{mochibox,selftest} "$root/usr/libexec/"
for name in $(sed -n '/ table\[\] = {/,/^};/p' "$here/userland/box.c" | grep -o '{ "[^"]*"' | cut -d'"' -f2); do
	case $name in               # where macOS has each command
	halt|mount|reboot|umount) ln -s ../usr/libexec/mochibox "$root/sbin/$name" ;;
	'['|cat|chmod|cp|date|df|echo|kill|ln|ls|mkdir|mv|ps|rm|rmdir|sleep|sync|test)
		ln -s ../usr/libexec/mochibox "$root/bin/$name" ;;
	chown|sysctl) ln -s ../libexec/mochibox "$root/usr/sbin/$name" ;;
	*) ln -s ../libexec/mochibox "$root/usr/bin/$name" ;;
	esac
done
cp -R "$here/rootfs/." "$root/"
# dyld and libSystem, if mochi/darwin/build.sh has built them
darwin=$top/BUILD/darwin/root
if [ -f "$darwin/usr/lib/dyld" ]; then
	cp -R "$darwin/." "$root/"
	install -m 755 "$top/BUILD/darwin/tests"/* "$root/usr/libexec/"
fi
# For reference, where Darwin keeps it: the loader gets its kernel from QEMU.
kernel=$top/BUILD/obj/${KERNEL_CONFIG:-RELEASE}_X86_64/kernel
if [ -f "$kernel" ]; then install -m 755 "$kernel" "$root/System/Library/Kernels/kernel"; fi

chmod -R u=rwX,go=rX "$root"
chmod 1777 "$root"/private/tmp "$root"/private/var/tmp "$root"/Users/Shared "$root"/cores
chmod 700 "$root"/private/var/vm
chmod 750 "$root"/private/var/root
chmod 600 "$root"/private/etc/master.passwd

mkdir -p "$(dirname "$image")"
rm -f "$image"
mkfs.ext4 -q -F -L mochi -E root_owner=0:0 -d "$root" "$@" "$image" "$size"
# With -d, files keep the owner they have here, which should be root in there.
if [ "$(id -u)" != 0 ]; then
	(cd "$root" && find . -mindepth 1 -printf '/%P\n') |
	    sed 's/.*/set_inode_field "&" uid 0\nset_inode_field "&" gid 0/' |
	    debugfs -w -f - "$image" >/dev/null 2>&1
fi
echo "$image: $(du -h --apparent-size "$image" | cut -f1) ext4"
