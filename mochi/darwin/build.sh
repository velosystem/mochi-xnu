#!/bin/bash
# Mochi: builds dyld and libSystem from Apple's sources, and their test programs.
# Output: BUILD/darwin/root (goes into the root volume), BUILD/darwin/MacOSX26.0.sdk (to build
# programs with, see mochi/darwin/cc) and BUILD/darwin/tests.
# Needs mochi/toolchain/setup.sh. Safe to re-run; arguments go to ninja.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
export MOCHI_TC=${MOCHI_TC:-/opt/mochi-tc}
src=$MOCHI_TC/src
out=$top/BUILD/darwin

[ -x "$MOCHI_TC/mochi/bin/clang" ] || { echo "run mochi/toolchain/setup.sh first" >&2; exit 1; }

# 1. The sources, as in macOS 26.0
clone() { # directory url tag [paths...]
	local d=$src/$1 url=$2 tag=$3
	shift 3
	if [ -e "$d" ]; then return; fi
	rm -rf "$d.part"
	GIT_LFS_SKIP_SMUDGE=1 git -c advice.detachedHead=false clone -q --depth 1 -b "$tag" \
	    ${1:+--filter=blob:none --sparse} "$url" "$d.part"
	if [ $# != 0 ]; then git -C "$d.part" sparse-checkout set "$@"; fi
	mv "$d.part" "$d"
}
mkdir -p "$src" "$out"
pids=()
while read -r name tag; do
	clone "$name" "https://github.com/apple-oss-distributions/$name" "$tag" &
	pids+=($!)
done <<'EOL'
architecture architecture-282
cctools cctools-1030.6.3
copyfile copyfile-230.0.1.0.1
dyld dyld-1323.3
Libc Libc-1725.0.11
libclosure libclosure-96
Libinfo Libinfo-600
Libm Libm-2026
libmalloc libmalloc-792.1.1
Libnotify Libnotify-344.0.1
libplatform libplatform-359.1.2
libpthread libpthread-539
Libsystem Libsystem-1356
removefile removefile-84
syslog syslog-404
EOL
clone llvm https://github.com/llvm/llvm-project llvmorg-21.1.0 cmake compiler-rt/include \
    compiler-rt/lib/builtins libc libcxx libcxxabi libunwind llvm/cmake runtimes &
pids+=($!)
for p in "${pids[@]}"; do wait "$p"; done

# 2. What xnu installs for user space
if [ ! -d "$out/xnu-headers" ]; then
	rm -rf "$out/xnu-headers.part"
	DSTROOT=$out/xnu-headers.part "$top/mochi/build-kernel.sh" installhdrs >"$out/xnu-headers.log" 2>&1 ||
	    { tail -20 "$out/xnu-headers.log" >&2; exit 1; }
	mv "$out/xnu-headers.part" "$out/xnu-headers"
fi

# 3. The libraries
python3 "$here/build.py" "$@"

# 4. The tests
t=$out/tests
mkdir -p "$t"
"$here/cc" -O -o "$t/dyntest" "$here/tests/dyntest.c"
"$here/cc" -O -dynamiclib -install_name @rpath/libdynplugin.dylib -o "$t/libdynplugin.dylib" "$here/tests/plugin.c"
"$here/c++" -O -std=c++20 -o "$t/cxxtest" "$here/tests/cxxtest.cpp"
echo "$out/root: dyld and libSystem"
