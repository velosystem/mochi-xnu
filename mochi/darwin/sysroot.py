#!/usr/bin/env python3
"""Mochi: assembles the userland headers (a macOS-like "SDK") in BUILD/darwin/MacOSX26.0.sdk.

XNU's own headers come from `make installhdrs`; the rest from Apple's published
sources in $MOCHI_TC/src. mochi/darwin/include fills in for what is not public.
"""
import glob, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from pbxproj import Project

TC = os.environ.get('MOCHI_TC', '/opt/mochi-tc')
BIN = TC + '/mochi/bin'
SRC = TC + '/src'
SDK = TOP + '/BUILD/darwin/MacOSX26.0.sdk'
INC, LOC = SDK + '/usr/include', SDK + '/usr/local/include'
PRIV = SDK + '/System/Library/Frameworks/System.framework/Versions/B/PrivateHeaders'
KSDK = TC + '/sdk/MacOSX.platform/Developer/SDKs/MacOSX26.1.sdk'


def run(cmd, **kw):
    env = dict(os.environ, PATH=BIN + ':' + os.environ['PATH'], **kw.pop('env', {}))
    r = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **kw)
    if r.returncode:
        sys.exit(f'{cmd}: failed\n' + r.stdout[-3000:])


def put(src, dst):
    """Copies a file or a tree to dst, a directory; replaces what is there."""
    for s in glob.glob(src) if '*' in src else [src]:
        d = os.path.join(dst, os.path.basename(s))
        if os.path.isdir(s):
            shutil.copytree(s, d, dirs_exist_ok=True)
        else:
            os.makedirs(dst, exist_ok=True)
            if os.path.lexists(d):
                os.unlink(d)
            shutil.copyfile(s, d)


def headers(proj, target, pub, priv):
    """What an Xcode target would install: its public and private headers."""
    p = Project(proj)
    for phase, path, st in p.files(target):
        a = st.get('ATTRIBUTES', [])
        if phase == 'Headers' and ('Public' in a or 'Private' in a):
            put(os.path.join(p.top, path), pub if 'Public' in a else priv)


def link(to, path):
    if os.path.lexists(path):
        os.unlink(path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    os.symlink(to, path)


def main():
    shutil.rmtree(SDK, ignore_errors=True)
    shutil.copytree(TOP + '/BUILD/darwin/xnu-headers', SDK, symlinks=True)
    run(['chmod', '-R', 'u+w', SDK])
    put(KSDK + '/usr/include/*', INC)           # Availability
    put(KSDK + '/usr/local/include/*.h', LOC)
    put(TOP + '/EXTERNAL_HEADERS/corecrypto', LOC)
    put(TOP + '/iokit/IOKit/IOReturn.h', INC + '/IOKit')
    v = os.path.dirname(PRIV)
    link('Versions/B/PrivateHeaders', v + '/../../PrivateHeaders')

    # Libc
    c = SRC + '/Libc'
    run(['bash', c + '/xcodescripts/headers.sh'], cwd=c, env=dict(
        SRCROOT=c, DSTROOT=SDK, SDK_INSTALL_HEADERS_ROOT='', DEPLOYMENT_LOCATION='YES', PLATFORM_NAME='macosx',
        VARIANT_PLATFORM_NAME='macosx', ARCHS='x86_64', CURRENT_ARCH='x86_64', MACOSX_DEPLOYMENT_TARGET='26.0',
        ACTION='install', SDKROOT=SDK, FEATURE_SDK='', DERIVED_FILES_DIR=TOP + '/BUILD/darwin/tmp'))
    run(['chmod', '-R', 'u+w', SDK])
    for t in ('libsystem_collections', 'libsystem_darwin.dylib'):
        headers(c + '/Libc.xcodeproj', t, INC + '/os', LOC + '/os')

    # libsyscall
    k = TOP + '/libsyscall'
    out = TOP + '/BUILD/darwin/syscall-hdr'
    os.makedirs(out + '/obj', exist_ok=True)
    run(['bash', k + '/xcodescripts/mach_install_mig.sh'], env=dict(
        SRCROOT=k, OBJROOT=out + '/obj', BUILT_PRODUCTS_DIR=out, SDKROOT=SDK, ARCHS='x86_64', PLATFORM_NAME='macosx',
        MIGCC=BIN + '/clang'))
    put(out + '/mig_hdr/include/*', INC)
    put(out + '/mig_hdr/local/include/*', LOC)
    for f in ('wrappers/gethostuuid.h', 'wrappers/spawn/spawn.h', 'wrappers/libproc/libproc.h'):
        put(f'{k}/{f}', INC)
    for f in ('wrappers/gethostuuid_private.h', 'wrappers/spawn/spawn_private.h', 'wrappers/spawn/spawn_filtering_private.h',
              'wrappers/libproc/libproc_private.h', 'wrappers/libproc/libproc_internal.h', 'wrappers/_libkernel_init.h'):
        put(f'{k}/{f}', LOC)
    for f in ('thread_self_restrict.h', 'tsd.h', 'proc.h'):
        put(f'{k}/os/{f}', LOC + '/os')
    put(k + '/os/proc.h', INC + '/os')

    # libplatform, libpthread, libmalloc, libdispatch, libclosure
    p = SRC + '/libplatform'
    put(p + '/include/*', INC)
    put(p + '/private/*', LOC)
    p = SRC + '/libpthread'
    headers(p + '/libpthread.xcodeproj', 'libsystem_pthread', INC + '/pthread', LOC + '/pthread')
    for n in ('pthread.h', 'pthread_impl.h', 'pthread_spis.h', 'sched.h'):
        link('pthread/' + n, f'{INC}/{n}')
    for n, t in (('posix_sched.h', 'posix_sched.h'), ('pthread_spinlock.h', 'spinlock_private.h'),
                 ('pthread_workqueue.h', 'workqueue_private.h')):
        link('pthread/' + t, f'{LOC}/{n}')
    put(LOC + '/pthread/tsd_private.h', PRIV)
    os.replace(PRIV + '/tsd_private.h', PRIV + '/pthread_machdep.h')
    put(p + '/include/sys/*', INC + '/sys')
    put(p + '/include/sys/*', PRIV + '/sys')
    put(p + '/private/sys/*', LOC + '/sys')
    p = SRC + '/libmalloc'
    put(p + '/include/malloc', INC)
    put(p + '/private/*.h', LOC)
    p = SRC + '/libdispatch'
    put(p + '/dispatch', INC)
    headers(p + '/libdispatch.xcodeproj', 'libdispatch', INC + '/dispatch', LOC + '/dispatch')
    for f in glob.glob(p + '/os/*.h'):
        n = os.path.basename(f)
        put(f, (LOC if 'private' in n or 'firehose' in n else INC) + '/os')
    headers(SRC + '/libclosure/Blocks.xcodeproj', 'Blocks-dynamic', INC, LOC)

    # dyld and Mach-O
    put(KSDK + '/usr/local/include/dyld/*', LOC + '/dyld')
    put(TOP + '/EXTERNAL_HEADERS/mach-o', INC)
    put(SRC + '/cctools/include/mach-o', INC)
    headers(SRC + '/dyld/dyld.xcodeproj', 'libdyld.dylib', INC + '/mach-o', LOC + '/mach-o')
    for f in ('dyld_priv.h', 'dyld_debug.h', 'dyld_gdb.h'):
        if os.path.exists(f'{INC}/mach-o/{f}'):
            os.unlink(f'{INC}/mach-o/{f}')
    defs = open(KSDK + '/usr/local/include/dyld/for_dyld_priv.inc').read()
    f = LOC + '/mach-o/dyld_priv.h'
    s = open(f).read()
    open(f, 'w').write('\n'.join(defs if '@VERSION_DEFS' in l else l for l in s.split('\n')))
    put(SRC + '/dyld/include/dlfcn.h', INC)
    put(SRC + '/dyld/include/dlfcn_private.h', LOC)
    put(SRC + '/dyld/include/objc-shared-cache.h', LOC)

    # The smaller ones
    for f in ('byte_order.h', 'alignment.h', 'i386'):
        put(f'{SRC}/architecture/{f}', INC + '/architecture')
    headers(SRC + '/Libnotify/Libnotify.xcodeproj', 'libnotify', INC, LOC)
    headers(SRC + '/copyfile/copyfile.xcodeproj', 'copyfile', INC, LOC)
    headers(SRC + '/removefile/removefile.xcodeproj', 'removefile', INC, LOC)
    i = SRC + '/Libinfo'
    script = open(i + '/xcodescripts/install_files.sh').read()
    for dst, files in re.findall(r'^InstallHeaders "?(\S+?)"? \\\n((?:.*\\\n)*.*)\n', script, re.M):
        for f in files.replace('\\', ' ').split():
            put(f'{i}/{f}', SDK + dst.replace('$EMBEDDED_PRIVATE_HEADERS_DIR', '/usr/include'))
    put(SRC + '/syslog/libsystem_asl.tproj/include/asl.h', INC)
    put(SRC + '/syslog/libsystem_asl.tproj/include/asl_*.h', LOC)
    put(SRC + '/llvm/libunwind/include/*', INC)
    cxx = INC + '/c++/v1'
    put(SRC + '/llvm/libcxx/include/*', cxx)
    put(SRC + '/llvm/libcxxabi/include/*', cxx)
    put(SRC + '/llvm/libcxx/vendor/llvm/default_assertion_handler.in', cxx)
    os.replace(cxx + '/default_assertion_handler.in', cxx + '/__assertion_handler')
    on = {'THREADS', 'MONOTONIC_CLOCK', 'TERMINAL', 'THREAD_API_PTHREAD', 'FILESYSTEM', 'RANDOM_DEVICE', 'LOCALIZATION', 'UNICODE',
          'WIDE_CHARACTERS'}
    s = open(cxx + '/__config_site.in').read()
    s = re.sub(r'#cmakedefine01 _LIBCPP_HAS_(\w+)', lambda m: f'#define _LIBCPP_HAS_{m[1]} {int(m[1] in on)}', s)
    s = re.sub(r'#cmakedefine01 (\w+)', r'#define \1 0', s)
    s = s.replace('#cmakedefine _LIBCPP_ABI_VERSION @_LIBCPP_ABI_VERSION@', '#define _LIBCPP_ABI_VERSION 1')
    s = s.replace('#cmakedefine _LIBCPP_ABI_NAMESPACE @_LIBCPP_ABI_NAMESPACE@', '#define _LIBCPP_ABI_NAMESPACE __1')
    s = s.replace('#cmakedefine _LIBCPP_PSTL_BACKEND_LIBDISPATCH', '#define _LIBCPP_PSTL_BACKEND_LIBDISPATCH')
    s = re.sub(r'#cmakedefine _LIBCPP_HARDENING_MODE_DEFAULT .*', '#define _LIBCPP_HARDENING_MODE_DEFAULT _LIBCPP_HARDENING_MODE_NONE', s)
    s = re.sub(r'#cmakedefine .*\n|@\w+@\n', '', s)
    open(cxx + '/__config_site', 'w').write(s)
    put(SRC + '/Libm/Source/Intel/math.h', INC)
    put(SRC + '/Libm/Source/Intel/fenv.h', INC)

    put(SRC + '/Libsystem/alloc_once_private.h', LOC + '/os')
    # An older name of visionOS, which the published Availability headers dropped
    f = INC + '/AvailabilityInternal.h'
    s = open(f).read()
    for line in [l for l in s.split('\n') if '#define' in l and '_PLATFORM_visionos' in l]:
        s = s.replace(line, line + '\n' + line.replace('PLATFORM_visionos', 'PLATFORM_xros'))
    open(f, 'w').write(s)
    f = INC + '/mach-o/dyld.h'
    s = open(f).read()
    open(f, 'w').write(s.replace('#ifdef __DRIVERKIT_19_0', '#define DYLD_EXCLAVEKIT_UNAVAILABLE\n\n#ifdef __DRIVERKIT_19_0', 1))

    # C++20 answers yes to __has_feature(modules) and would get Clang's own stddef.h, in the wrong order
    for root, _, files in os.walk(SDK):
        for n in files:
            f = root + '/' + n
            if n.endswith('.h') and not os.path.islink(f):
                s = open(f, encoding='latin-1').read()
                if '&& __has_feature(modules)' in s:
                    open(f, 'w', encoding='latin-1').write(s.replace('&& __has_feature(modules)', '&& 0'))

    for d in ('usr/include', 'usr/local/include'):
        if os.path.isdir(f'{HERE}/include/{d}'):
            put(f'{HERE}/include/{d}/*', f'{SDK}/{d}')


main()
