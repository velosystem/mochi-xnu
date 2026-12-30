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
mkdir -p "$root"/{bin,sbin,dev,etc,root,tmp,usr/bin,var,mnt}
chmod 1777 "$root/tmp"
install -m 755 "$bin/launchd" "$root/sbin/launchd"
install -m 755 "$bin"/{sh,mochibox,selftest} "$root/bin/"
for name in $(sed -n '/ table\[\] = {/,/^};/p' "$here/userland/box.c" | grep -o '{ "[^"]*"' | cut -d'"' -f2); do
	case $name in
	halt|reboot|mount|umount|sysctl|dmesg) ln -s ../bin/mochibox "$root/sbin/$name" ;;
	*) ln -s mochibox "$root/bin/$name" ;;
	esac
done
cp -R "$here/rootfs/." "$root/"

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
