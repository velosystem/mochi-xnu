#!/bin/bash
# Cross-build the XNU kernel. Output: $OBJROOT/<CONFIG>_X86_64/kernel*
set -euo pipefail
SRCROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=${MOCHI_TC:-/opt/mochi-tc}
CONFIG=${KERNEL_CONFIG:-RELEASE}
export OBJROOT=${OBJROOT:-$SRCROOT/BUILD/obj} SYMROOT=${SYMROOT:-$SRCROOT/BUILD/sym} DSTROOT=${DSTROOT:-$SRCROOT/BUILD/dst}
B=$TC/mochi/bin
cd "$SRCROOT"
if command -v ccache >/dev/null; then CCACHE=${CCACHE-ccache}; fi
# The symbol sets are only for linking kexts, which this system does not load, and
# they list C++ methods that the iig replacement does not generate: skip them.
xnu_make() {
	make -j"$(nproc)" "$@" \
	    SDKROOT=macosx HOST_SDKROOT=macosx XCRUN="$B/xcrun" \
	    HOST_CC="$B/host-cc" HOST_CODESIGN="$B/codesign" HOST_OS_VERSION=15.0 \
	    HOST_FLEX="$(command -v flex)" HOST_BISON="$(command -v bison)" HOST_GM4="$(command -v m4)" \
	    ARCH_CONFIGS=X86_64 KERNEL_CONFIGS="$CONFIG" PLATFORM=MacOSX \
	    OBJROOT="$OBJROOT" SYMROOT="$SYMROOT" DSTROOT="$DSTROOT" \
	    BUILD_WERROR=0 OTHER_WARNFLAGS= CWARNFLAGS=-w CXXWARNFLAGS=-w BUILD_DSYM=0 DO_CTFMERGE=0 BUILD_LTO=0 KEXT_CREATE_SYMBOL_SET=/bin/true \
	    SYSCTL_HW_PHYSICALCPU=$(nproc) SYSCTL_HW_LOGICALCPU=$(nproc) MEMORY_SIZE=$(( $(getconf _PHYS_PAGES) * 4096 )) \
	    DATA_INSTALL_FLAGS="-m 0644" EXEC_INSTALL_FLAGS="-m 0755" ${CCACHE:+CCACHE=$CCACHE} PLUTIL=true RM="rm -f" \
	    RC_DARWIN_KERNEL_VERSION=25.1.0 RC_ARCHS=x86_64
}

# libfirehose_kernel.a comes from libdispatch, but needs xnu's exported headers.
# clang swallows -lcc_kext (compiler-rt), so the few builtins needed ride along.
SDK=$("$B/xcrun" -show-sdk-path)
LIB=$SDK/usr/local/lib/kernel
if [ ! -f "$LIB/libfirehose_kernel.a" ]; then
	xnu_make exporthdrs
	E=$OBJROOT/EXPORT_HDRS; L=$TC/src/libdispatch; T=$(mktemp -d); mkdir -p "$LIB"
	"$B/clang" -mkernel -nostdlibinc -O2 -w -fno-builtin -fblocks -std=gnu11 \
	    -DKERNEL=1 -DKERNEL_PRIVATE -DPRIVATE -DXNU_KERNEL_PRIVATE -DDISPATCH_USE_DTRACE=0 \
	    -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 -DOS_FIREHOSE_SPI=1 -DAPPLE \
	    -Dx86_64 -DX86_64 -D__X86_64__ -DLP64 -DPAGE_SIZE_FIXED -DXNU_TARGET_OS_OSX \
	    -DXNU_PLATFORM_MacOSX -D__MACHO__=1 -DMACH -DCONFIG_X86_64 -DDEVELOPMENT=0 -DDEBUG=0 \
	    -I"$L" -I"$L/src/firehose" -I"$SDK/usr/local/include/kernel" \
	    -I"$E/osfmk" -I"$E/bsd" -I"$E/libkern" -I"$E/libkern/firehose" -I"$E/iokit" -I"$E/pexpert" \
	    -I"$E/security" -IEXTERNAL_HEADERS -I"$SDK/usr/local/include" -I"$SDK/usr/include" \
	    -c "$L/src/firehose/firehose_buffer.c" -o "$T/firehose_buffer.o"
	"$B/clang" -mkernel -O2 -w -c "$SRCROOT/mochi/toolchain/cc_kext.c" -o "$T/cc_kext.o"
	"$B/libtool" -static -o "$LIB/libfirehose_kernel.a" "$T/firehose_buffer.o" "$T/cc_kext.o"
	rm -rf "$T"
fi

xnu_make "${@:-all}"
