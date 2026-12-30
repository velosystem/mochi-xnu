#!/bin/bash
# Fetch/build everything needed to cross-build XNU (x86_64) on Linux.
# Installs into $MOCHI_TC (default /opt/mochi-tc).  Safe to re-run.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SRCROOT=$(cd "$HERE/../.." && pwd)
TC=${MOCHI_TC:-/opt/mochi-tc}
SDKVER=26.1
SDK=$TC/sdk/MacOSX.platform/Developer/SDKs/MacOSX$SDKVER.sdk

need() { command -v "$1" >/dev/null || { echo "missing host tool: $1 (apt install $2)" >&2; exit 1; }; }
need flex flex; need bison bison; need unifdef unifdef; need cmake cmake; need ninja ninja-build
need csh tcsh; need curl curl; need git git; need gcc gcc; need m4 m4; need mkfs.ext4 e2fsprogs; need python3 python3

# 1. clang + Apple ld64/cctools (conda-forge ships Linux-hosted builds)
if [ ! -x "$TC/bin/clang-21" ] || [ ! -x "$TC/bin/x86_64-apple-darwin13.4.0-ld" ]; then
	mkdir -p "$TC.mm"
	curl -fsSL https://conda.anaconda.org/conda-forge/linux-64/micromamba-2.10.0-1.tar.bz2 | tar xj -C "$TC.mm" bin/micromamba
	"$TC.mm/bin/micromamba" create -y -q -r "$TC.mm" -p "$TC" --override-channels -c conda-forge \
	    clang=21 clangxx=21 llvm-tools=21 lld=21 ld64_osx-64=956.6 cctools_osx-64=1030.6.3
	rm -rf "$TC.mm"
fi

fetch() { # repo tag
	[ -d "$TC/src/$1/.git" ] || GIT_LFS_SKIP_SMUDGE=1 git clone -q --depth 1 -b "$2" \
	    "https://github.com/apple-oss-distributions/$1" "$TC/src/$1"
}
mkdir -p "$TC/src" "$TC/mochi/bin" "$TC/mochi/libexec"
fetch bootstrap_cmds bootstrap_cmds-138
fetch AvailabilityVersions AvailabilityVersions-157.2
fetch libdispatch libdispatch-1542.0.4

# 2. Wrappers.  XNU's makefiles look tools up with xcrun, so provide one.
B=$TC/mochi/bin
P=$TC/bin/x86_64-apple-darwin13.4.0
for t in strip lipo libtool otool nm nmedit codesign_allocate install_name_tool ar ranlib; do
	ln -sf "$P-$t" "$B/$t"
done
ln -sf "$P-ld" "$B/ld"
ln -sf "$TC/bin/dsymutil" "$B/dsymutil"
ln -sf "$TC/bin/llvm-objdump" "$B/objdump"
for t in clang clang++; do
	cat > "$B/$t" <<EOW
#!/bin/sh
exec $TC/bin/$t --no-default-config -target x86_64-apple-macosx$SDKVER -B$B -Qunused-arguments "\$@"
EOW
	chmod +x "$B/$t"
done
cp "$HERE/host-cc" "$B/host-cc"
sed "s|@TC@|$TC|g; s|@SDK@|$SDK|g; s|@SDKVER@|$SDKVER|g" "$HERE/xcrun.in" > "$B/xcrun"
printf '#!/bin/sh\nexit 0\n' > "$B/codesign"
cp "$HERE/iig.py" "$B/iig"; chmod +x "$B/iig"
chmod +x "$B/host-cc" "$B/xcrun" "$B/codesign"
rm -rf "$TC/mochi/host-include"; cp -r "$HERE/host-include" "$TC/mochi/host-include"
mkdir -p "$TC/mochi/host-include/mach-o"
cp "$SRCROOT"/EXTERNAL_HEADERS/mach-o/{loader,nlist,fat,reloc}.h "$TC/mochi/host-include/mach-o/" 2>/dev/null || true

# 3. migcom
if [ ! -x "$TC/mochi/libexec/migcom" ]; then
	w=$(mktemp -d); cp "$TC"/src/bootstrap_cmds/migcom.tproj/* "$w"
	( cd "$w"; bison -y -d parser.y; mv y.tab.c parser.c; cp y.tab.h parser.h; flex -o lexxer.c lexxer.l
	  gcc -w -std=gnu11 -D_GNU_SOURCE -Ulinux -D__private_extern__= -O1 -I. -I"$HERE/mig-include" -DMIG_VERSION='"bootstrap_cmds-138"' \
	    error.c global.c header.c mig.c routine.c server.c statement.c string.c type.c user.c utils.c \
	    parser.c lexxer.c -o "$TC/mochi/libexec/migcom" )
	rm -rf "$w"
fi
sed -e 's|/usr/bin/arch|echo x86_64|' "$TC/src/bootstrap_cmds/migcom.tproj/mig.sh" > "$B/mig"; chmod +x "$B/mig"

# 4. Minimal "SDK": only the availability headers XNU expects from outside its own tree
if [ ! -f "$SDK/usr/include/AvailabilityVersions.h" ]; then
	A=$TC/src/AvailabilityVersions
	rm -rf "$A/obj"
	cmake -S "$A" -B "$A/obj" -GNinja -DSRCROOT="$A" -DOBJROOT="$A/obj" -DSYMROOT="$A/sym" -DDSTROOT="$SDK" \
	    -DDRIVERKIT=0 -DCONFIG_EXCLAVEKIT=0 -DCONFIG_EXCLAVECORE=0 -DCONFIG_KERNELKIT=0 \
	    -DINSTALL_KERNEL_HEADERS=1 -DSYSTEM_PREFIX= -DAV_VERSION=157.2 >/dev/null
	ninja -C "$A/obj" install >/dev/null
fi

# 5. Kernel-side firehose header (libdispatch) and an empty AppleFeatures.h
K=$SDK/usr/local/include/kernel; mkdir -p "$K/os"
unifdef -DKERNEL=1 -DOS_FIREHOSE_SPI=1 -DOS_VOUCHER_ACTIVITY_SPI_TYPES=1 -UOS_VOUCHER_ACTIVITY_SPI \
    "$TC/src/libdispatch/os/firehose_buffer_private.h" > "$K/os/firehose_buffer_private.h" || [ $? -eq 1 ]
echo '/* no published feature flags */' > "$K/AppleFeatures.h"
echo "toolchain ready: $TC"
