#!/usr/bin/env python3
"""Mochi: builds dyld and libSystem from Apple's sources.

  mochi/darwin/build.py [ninja targets...]

Writes BUILD/darwin/build.ninja from the source lists in Apple's Xcode projects
and runs it. The result goes to BUILD/darwin/root, ready for the root volume.
"""
import fnmatch, glob, os, re, shlex, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from pbxproj import Project

TC = os.environ.get('MOCHI_TC', '/opt/mochi-tc')
BIN = TC + '/mochi/bin'
SRC = TC + '/src'
OUT = TOP + '/BUILD/darwin'
SDK = OUT + '/MacOSX26.0.sdk'         # clang looks for the version in the name
GEN = OUT + '/gen'
ROOT = OUT + '/root'
XNU = TOP
PRIV = SDK + '/System/Library/Frameworks/System.framework/PrivateHeaders'

TARGET = '-target x86_64-apple-macosx26.0'
COMMON = (f'{TARGET} -isysroot {SDK} -nostdlibinc -Os -g0 -w -fno-common -fdollars-in-identifiers '
          f'-Wno-error=int-conversion -Wno-error=incompatible-pointer-types -Wno-error=incompatible-function-pointer-types '
          f'-Werror=implicit-function-declaration -Werror=return-type')
SYSINC = f'-F{SDK}/System/Library/Frameworks -isystem {PRIV} -isystem {SDK}/usr/local/include -isystem {SDK}/usr/include'

out = []                # lines of build.ninja
objs_seen = {}


def q(s):
    return s.replace('$', '$$')


def obj(tag, src, flags, order=''):
    """One object file; tag keeps the variants of a source apart."""
    rel = src
    for base, name in ((GEN, 'gen'), (SRC, ''), (XNU, 'xnu')):
        if src.startswith(base + '/'):
            rel = name + src[len(base):].replace('/patched/', '/')
            break
    o = f'{OUT}/obj/{tag}/{rel.strip("/")}.o'
    if objs_seen.setdefault(o, flags) != flags:
        raise SystemExit(f'{o}: two sets of flags')
    lang = {'.s': '-x assembler-with-cpp', '.S': '-x assembler-with-cpp', '.cpp': '' if '-std=' in flags else '-std=gnu++2b', '.mm': '-std=gnu++2b',
            '.c': '' if '-std=' in flags else '-std=gnu11'}[os.path.splitext(src)[1]]
    comp = 'cxx' if src.endswith(('.cpp', '.mm')) else 'cc'
    if src.endswith(('.s', '.S')):              # $MACRO(x) in assembly
        flags = flags.replace('-fdollars-in-identifiers', '-fno-dollars-in-identifiers')
    flags = flags.replace('-fno-typed-memory-operations', '')           # Apple's clang only
    if ('build', o) not in objs_seen:
        objs_seen['build', o] = 1
        out.append(f'build {o}: {comp} {q(src)} | {SDK}/.done {order}\n  flags = {q(flags)} {lang}\n')
    return o


def objs(tag, base, srcs, flags, order='', cxx=''):
    r = []
    for s in srcs:
        s, extra = s if isinstance(s, tuple) else (s, '')
        r.append(obj(tag, os.path.join(base, s), flags + (' ' + extra if extra else '') +
                     (' ' + cxx if s.endswith('.cpp') else ''), order))
    return r


def patched(src, *changes, name=None):
    """A copy of a source with small replacements; each must match."""
    t = open(src, encoding='latin-1').read()
    for a, b in changes:
        if a not in t:
            raise SystemExit(f'{src}: no {a!r} to replace')
        t = t.replace(a, b)
    dst = f'{GEN}/patched/' + (name or os.path.relpath(src, SRC if src.startswith(SRC + '/') else XNU))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.exists(dst) or open(dst, encoding='latin-1').read() != t:
        open(dst, 'w', encoding='latin-1').write(t)
    return dst


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.exists(path) or open(path).read() != text:
        open(path, 'w').write(text)


def archive(name, objects):
    a = f'{OUT}/lib/{name}'
    out.append(f'build {a}: ar {" ".join(q(o) for o in dict.fromkeys(objects))}\nbuild {name}: phony {a}\n')
    return a


def glob_all(base, *pats):
    r = []
    for p in pats:
        r += sorted(os.path.relpath(f, base) for f in glob.glob(os.path.join(base, p)))
    return r


# ---- libsystem_kernel (from this tree) ---------------------------------------

def libsyscall():
    k = XNU + '/libsyscall'
    inc = ' '.join(f'-I{k}/{d}' for d in ('mach', 'os', 'wrappers', 'wrappers/string', 'wrappers/libproc', 'wrappers/libproc/spawn'))
    h = OUT + '/syscall-hdr'
    inc += f' -I{h}/internal_hdr/include -I{h}/mig_hdr/local/include -I{h}/mig_hdr/include -I{GEN}/mig'
    flags = (f'{COMMON} {inc} {SYSINC} -fno-stack-protector -fno-stack-check -fno-builtin-calloc '
             '-momit-leaf-frame-pointer -DLIBSYSCALL_INTERFACE -D__DARWIN_VERS_1050=1 -DNO_SYSCALL_LEGACY -DSYSCALL_PRE1050 '
             '-DCF_OPEN_SOURCE -DCF_EXCLUDE_CSTD_HEADERS -DDEBUG -D_FORTIFY_SOURCE=0')
    p = Project(k + '/Libsyscall.xcodeproj')
    res, migs, migh = [], [], []
    # Its table of USB and FireWire messages needs headers from elsewhere.
    patched(k + '/mach/err_iokit.sub', ('#if !(TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR)', '#if 0'), name='sub/err_iokit.sub')
    codes = patched(k + '/mach/error_codes.c', ('"err_iokit.sub"', f'"{GEN}/patched/sub/err_iokit.sub"'))
    for path, extra in p.sources('Libsyscall_static'):
        if path == 'mach/error_codes.c':
            path = codes
        if path.endswith('.defs'):
            n = os.path.basename(path)[:-5]
            u = f'{GEN}/mig/{n}User.c'
            out.append(f'build {u} {GEN}/mig/{n}Server.c {GEN}/mig/{n}.h {GEN}/mig/{n}Server.h: mig {k}/{path} | {SDK}/.done\n  dir = {GEN}/mig\n  name = {n}\n')
            migs.append(u)
            migh.append(f'{GEN}/mig/{n}Server.h')
            if n == 'exc':
                migs.append(f'{GEN}/mig/{n}Server.c')
        else:
            res.append((path, extra))
    order = '|| ' + ' '.join(migh)
    static = objs('kernel', k, res, flags, order) + objs('kernel', '/', migs, flags, order)
    # One small file for each system call
    d = GEN + '/syscalls'
    if not os.path.exists(d + '/stubs.list'):
        os.makedirs(d, exist_ok=True)
        subprocess.run(['perl', k + '/xcodescripts/create-syscalls.pl', XNU + '/bsd/kern/syscalls.master', k + '/custom',
                        k + '/Platforms', 'MacOSX', d], env=dict(os.environ, ARCHS='x86_64'), check=True, stdout=subprocess.DEVNULL)
    stubs = [l.strip() for l in open(d + '/stubs.list') if l.strip()]
    static += objs('kernel', '/', stubs, f'{COMMON} -I{k}/custom {SYSINC}')
    dyn = objs('kernel-dyn', k, p.sources('Libsyscall_dynamic'), flags, order)
    archive('libsystem_kernel.a', static)
    return static + dyn


# ---- libsystem_platform ------------------------------------------------------

def libplatform():
    p = SRC + '/libplatform'
    pats = ['src/init.c', 'src/simple/*.c', 'src/atomics/init.c', 'src/atomics/common/*.c', 'src/atomics/x86_64/*',
            'src/cachecontrol/x86_64/*.s', 'src/os/*.c', 'src/setjmp/generic/*.c', 'src/setjmp/x86_64/*.s',
            'src/string/generic/*.c', 'src/timingsafe/x86_64/*.c', 'src/ucontext/generic/*.c', 'src/ucontext/x86_64/*.s',
            'src/cachecontrol/generic/*.c']
    flags = (f'{COMMON} -I{p}/private -I{p}/include -I{p}/internal -I{p}/src/os/resolver {SYSINC} -fno-stack-protector '
             '-momit-leaf-frame-pointer -fno-builtin -D_FORTIFY_SOURCE=0 -DOSATOMIC_USE_INLINED=0 -DOSATOMIC_DEPRECATED=0 '
             '-DOSSPINLOCK_DEPRECATED=0 -DOS_UNFAIR_LOCK_INLINE=0 -DVARIANT_NO_RESOLVERS=1')
    dyn, sta = [], []
    for f in glob_all(p, *pats):
        fl = flags + (' -DOSSPINLOCK_USE_INLINED=' + ('0' if '/os/' in f else '1'))
        dyn += objs('platform', p, [f], fl)
        sta += objs('platform-dyld', p, [f], fl + ' -DVARIANT_DYLD=1 -DVARIANT_STATIC=1')
    archive('libplatform.a', sta)
    return dyn


# ---- libsystem_pthread -------------------------------------------------------

def libpthread():
    p = SRC + '/libpthread'
    flags = (f'{COMMON} -I{p}/src/resolver -I{p}/private -I{p}/include -I{p} {SYSINC} -fno-stack-protector -fno-stack-check '
             '-fno-builtin -momit-leaf-frame-pointer -D__LIBC__ -D__POSIX_LIB__ -D__DARWIN_UNIX03=1 -D__DARWIN_64_BIT_INO_T=1 '
             '-D__DARWIN_NON_CANCELABLE=1 -D__DARWIN_VERS_1050=1 -D_FORTIFY_SOURCE=0 -D_os_xbs_chrooted=0 -D__PTHREAD_BUILDING_PTHREAD__=1 '
             '-D__PTHREAD_EXPOSE_INTERNALS__ -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1')
    pj = Project(p + '/libpthread.xcodeproj')
    archive('libpthread.a', objs('pthread-dyld', p, pj.sources('libpthread dyld'), flags + ' -DVARIANT_STATIC=1 -DVARIANT_DYLD=1'))
    return objs('pthread', p, pj.sources('libsystem_pthread'), flags)


# ---- libsystem_c, libsystem_darwin, libsystem_collections --------------------

def libc():
    c = SRC + '/Libc'
    pj = Project(c + '/Libc.xcodeproj')
    base = ('-D__LIBC__ -D__DARWIN_UNIX03=1 -D__DARWIN_64_BIT_INO_T=1 -D__DARWIN_NON_CANCELABLE=1 -D__DARWIN_VERS_1050=1 '
            '-D_FORTIFY_SOURCE=0 -D_os_xbs_chrooted=0')
    inc = ' '.join(f'-I{x}' for x in (c, c + '/include', c + '/gen', c + '/locale', c + '/locale/FreeBSD',
                                      c + '/stdtime/FreeBSD', c + '/darwin', c + '/stdio', c + '/stdio/FreeBSD'))
    os.makedirs(GEN + '/libc/x86_64', exist_ok=True)
    subprocess.run(['perl', c + '/xcodescripts/generate_features.pl'], check=True, stdout=subprocess.DEVNULL, env=dict(
        os.environ, SRCROOT=c, VARIANT_PLATFORM_NAME='macosx', ARCHS='x86_64', DERIVED_FILES_DIR=GEN + '/libc'))
    inc += f' -I{GEN}/libc/x86_64'
    fbsd = f'-I{c}/fbsdcompat -I{c}/gdtoa -I{c}/gdtoa/FreeBSD'
    std = f'{COMMON} %s {inc} {SYSINC} {base}'
    skip = ('kvm.c', 'nlist.c', 'OSMemoryNotification.c',
            'nsap_addr.c')                      # OSI addresses, with a buffer from libresolv

    def pick(target, keep=None):
        return [(p, x.replace('$(SRCROOT)', c).replace('$(FreeBSD_CFLAGS)', '')) for p, x in pj.sources(target) if os.path.basename(p) not in skip and not p.endswith(('.d', '.defs'))
                and (keep is None or os.path.basename(p) in keep)]
    o = objs('c', c, glob_all(c, 'x86_64/gen/*.c', 'x86_64/gen/*.s', 'x86_64/gen/*.S', 'x86_64/string/*.s'), std % '')
    o += objs('c', c, pick('Base'), std % '')
    o += objs('c', c, pick('FreeBSD'), std % fbsd + f' -include {c}/fbsdcompat/_fbsd_compat_.h')
    o += objs('c', c, pick('NetBSD'), std % f'-I{c}/nbsdcompat' + f' -include {c}/nbsdcompat/_nbsd_compat_.h')
    o += objs('c', c, pick('TRE'), std % f'-I{c}/regex/TRE -I{c}/regex/FreeBSD' + ' -DHAVE_CONFIG_H')
    o += objs('c', c, pick('FortifySource'), std % '')

    # The variants of functions: name$NOCANCEL, name$DARWIN_EXTSN, name$1050, inode32
    v = std % fbsd + ' -DBUILDING_VARIANT'
    cancel = 'creat sigcompat lockf nanosleep pause sleep termios usleep wait waitpid recv send system'.split()
    extsn = 'popen fdopen fopen realpath getgroups'.split()
    ino32 = 'fts getmntinfo glob nftw opendir readdir rewinddir scandir seekdir telldir scandir_b statx_np'.split()
    for tag, target, names, d in (
            ('c-cancel', 'Variant_Cancelable', cancel, '-DVARIANT_CANCELABLE -U__DARWIN_NON_CANCELABLE -D__DARWIN_NON_CANCELABLE=0'),
            ('c-extsnc', 'Variant_DarwinExtsn_Cancelable', extsn, '-DVARIANT_CANCELABLE -DVARIANT_DARWINEXTSN -U__DARWIN_NON_CANCELABLE '
             '-D__DARWIN_NON_CANCELABLE=0'),
            ('c-1050', 'Variant_Pre1050', ['daemon'], '-U__DARWIN_VERS_1050 -D__DARWIN_VERS_1050=0 -DVARIANT_PRE1050'),
            ('c-ino32', 'Variant_Inode32', ino32, '-U__DARWIN_64_BIT_INO_T -D__DARWIN_64_BIT_INO_T=0 -DVARIANT_INODE32')):
        for p, x in pick(target, [n + '.c' for n in names]):
            f = v + ' ' + d + (f' -include {c}/fbsdcompat/_fbsd_compat_.h' if '/FreeBSD/' in p else '')
            o += objs(tag, c, [(p, x)], f)

    # What dyld is linked with
    names = ('arc4random closedir dirfd getcwd getpagesize nanosleep opendir readdir scandir sysctl sysctlbyname telldir usleep '
             'atexit exit gettimeofday heapsort merge qsort reallocf realpath bcopy strcat strdup strrchr _libc_init subsystem').split()
    d = [(p, x) for p, x in pick('libc_dyld', [n + '.c' for n in names])]
    f = std % fbsd + (' -fno-stack-check -DVARIANT_STATIC -DVARIANT_CANCELABLE -DVARIANT_DARWINEXTSN -U__DARWIN_NON_CANCELABLE '
                      '-D__DARWIN_NON_CANCELABLE=0')
    archive('libc_dyld.a', [y for p, x in d for y in objs(
        'c-dyld', c, [(p, x)], f + (f' -include {c}/fbsdcompat/_fbsd_compat_.h' if '/FreeBSD/' in p else ''))])
    # The extended APFS call of dirstat() is not public: count the slow way, as on other volumes.
    ds = patched(c + '/libdarwin/dirstat.c', ('#define HAS_APFS', '#undef HAS_APFS'))
    dar = objs('darwin', c, [(ds, x) if p.endswith('/dirstat.c') else (p, x) for p, x in pick('libsystem_darwin.dylib')], std % f'-I{c}/libdarwin -iquote {c}/libdarwin/h' +
               ' -D_LIBC_NO_FEATURE_VERIFICATION=1 -DDARWIN_BUILDING_LIBSYSTEM_DARWIN=1 -DOS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE=1')
    col = objs('collections', c, pick('libsystem_collections'), std % f'-I{c}/collections')
    return o, dar, col


# ---- The other parts ---------------------------------------------------------

def probes(src):
    """An empty header for a DTrace provider: the probes compile to nothing."""
    t = open(src).read()
    prov = re.search(r'provider\s+(\w+)', t)[1]
    r = f'/* From {os.path.basename(src)} */\n'
    for n, args in re.findall(r'probe\s+(\w+)\s*\((.*?)\)\s*;', t, re.S):
        m = f'{prov}_{n}'.replace('__', '_').upper()
        r += f'#define {m}(...) do {{ }} while (0)\n#define {m}_ENABLED() 0\n'
    dst = GEN + '/dtrace/' + os.path.basename(src)[:-2] + '.h'
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.exists(dst) or open(dst).read() != r:
        open(dst, 'w').write(r)


def libmalloc():
    m = SRC + '/libmalloc'
    probes(m + '/src/magmallocProvider.d')
    flags = (f'{COMMON} -I{GEN}/dtrace -I{m}/include -I{m}/private -I{m}/resolver -I{m}/src {SYSINC} -momit-leaf-frame-pointer '
             '-DOS_VARIANT_NOTRESOLVED=1 -DOS_VARIANT_RESOLVED=1 -D_FORTIFY_SOURCE=0 -DOSATOMIC_USE_INLINED=1 -DOS_UNFAIR_LOCK_INLINE=1 -DNDEBUG -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1')
    pj = Project(m + '/libmalloc.xcodeproj')
    return objs('malloc', m, [x for x in pj.sources('libsystem_malloc') if x[0].endswith('.c')], flags)


def mig(src, name, inc=''):
    """MIG stubs outside the kernel library; returns (user.c, server.c, header)."""
    d = f'{GEN}/mig-user'               # apart: the kernel library's has a notify.h
    r = [f'{d}/{name}User.c', f'{d}/{name}Server.c', f'{d}/{name}.h', f'{d}/{name}Server.h']
    out.append(f'build {" ".join(r)}: mig {src} | {SDK}/.done\n  dir = {d}\n  name = {name}\n  extra = {inc}\n')
    return r


def libdispatch():
    # The published header uses a type before it defines it.
    d = GEN + '/libdispatch'
    if not os.path.exists(d + '/src/queue_internal.h'):
        shutil.copytree(SRC + '/libdispatch', d, ignore=shutil.ignore_patterns('.git'), dirs_exist_ok=True)
        s = open(d + '/src/queue_internal.h').read()
        t = s[s.index('typedef struct dispatch_pthread_root_queue_observer_hooks_s {'):]
        t = t[:t.index('hooks_t;') + 8] + '\n'
        first = s.index('#define DISPATCH_QUEUE_STATE_INIT_VALUE')
        write(d + '/src/queue_internal.h', s[:first] + t + s[first:].replace(t, '', 1))
    m = [mig(f'{d}/src/{n}.defs', os.path.basename(n), f'-I{d}/src') for n in ('protocol', 'firehose/firehose', 'firehose/firehose_reply')]
    flags = (f'{COMMON} -I{d} -I{d}/src -I{d}/private -I{GEN}/mig-user -isystem {SDK}/usr/include/c++/v1 {SYSINC} -fblocks -momit-leaf-frame-pointer '
             '-D__DISPATCH_BUILDING_DISPATCH__=1 -D__PTHREAD_EXPOSE_INTERNALS__=1 -DDISPATCH_USE_DTRACE=0 -DDISPATCH_SEND_ACTIVITY_IN_MSGV=0 '
             f'-include {HERE}/stubs/dispatch_prefix.h -DUSE_OBJC=0 -DHAVE_OBJC=0 '
             '-DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1')
    pj = Project(d + '/libdispatch.xcodeproj')
    src = [x for x in pj.sources('libdispatch') if x[0].endswith(('.c', '.cpp'))]
    order = '|| ' + ' '.join(h for r in m for h in r[2:])
    o = objs('dispatch', d, src, flags + ' -fno-exceptions', order, cxx='-std=gnu++17')
    return o + objs('dispatch', '/', [m[0][0], m[0][1], m[1][0], m[2][1], HERE + '/stubs/work_interval_instance.c'], flags, order)


def small():
    r = {}
    b = SRC + '/libclosure'
    r['libsystem_blocks'] = objs('blocks', b, ['runtime.cpp', 'data.c', 'generic_helpers.c'],
                                 f'{COMMON} -I{b} -isystem {SDK}/usr/include/c++/v1 {SYSINC} -fno-exceptions -fno-rtti')
    c = SRC + '/copyfile'
    r['libcopyfile'] = objs('copyfile', c, 
                            [(patched(c + '/copyfile.c', ('#if !TARGET_OS_IPHONE\n#include <quarantine.h>', '#if 0 /* no quarantine */')), ''),
                             'xattr_flags.c'], f'{COMMON} -I{c} {SYSINC} -D__DARWIN_NOW_CANCELABLE=1')
    c = SRC + '/removefile'
    r['libremovefile'] = objs('removefile', c, Project(c + '/removefile.xcodeproj').sources('removefile'),
                              f'{COMMON} -I{c} {SYSINC} -D__DARWIN_NOW_CANCELABLE=1')
    n = SRC + '/Libnotify'
    m = mig(n + '/notify_ipc.defs', 'notify_ipc', f'-I{n}')
    mo = mig(n + '/notify_old_ipc.defs', 'notify_old_ipc', f'-I{n}')
    probes(n + '/notify_probes.d')
    r['libsystem_notify'] = objs('notify', n, ['libnotify.c', 'notify_client.c', 'table.c'],
                                 f'{COMMON} -I{n} -I{GEN}/mig-user -I{GEN}/dtrace {SYSINC}', f'|| {m[2]} {mo[2]}') + \
        objs('notify', '/', [m[0]], f'{COMMON} -I{n} -I{GEN}/mig-user {SYSINC}')
    i = SRC + '/Libinfo'
    inc = ' '.join(f'-I{x}' for x in [i + '/Libinfo'] + sorted(glob.glob(i + '/*.subproj')) + [i])
    r['libsystem_info'] = objs('info', i, [
        patched(i + '/lookup.subproj/si_module.c', ('{ "mdns", si_module_static_mdns, NULL },', '')) if n.endswith('/si_module.c') else n
        for n, x in Project(i + '/Libinfo.xcodeproj').sources('Libinfo')
        # Not here: NIS, and the lookups that ask mDNSResponder or opendirectoryd.
        if not re.search(r'(yp\w*|xdr_\w*|innetgr|res_query|mdns_module|ds_module|muser_module|darwin_directory|od_debug|configuration_profile)\.c$', n) or
        n.startswith('rpc.')],
                               f'{COMMON} {inc} {SYSINC} -DDARWIN -DINET6=1')
    l = SRC + '/llvm'
    f = f'{COMMON} -I{l}/libunwind/include -I{l}/libunwind/src {SYSINC} -D_LIBUNWIND_IS_NATIVE_ONLY -funwind-tables -fno-exceptions -fno-rtti'
    r['libunwind'] = objs('unwind', l + '/libunwind/src', 
                         [f for f in glob_all(l + '/libunwind/src', '*.cpp', '*.c', 'UnwindRegisters*.S') if not re.search('seh|AIX|EHABI|wasm', f)], f)
    b = l + '/compiler-rt/lib/builtins'
    skip = {'floatdidf.c', 'floatdisf.c', 'emutls.c', 'enable_execute_stack.c', 'eprintf.c', 'gcc_personality_v0.c', 'apple_versioning.c', 'clear_cache.c', 'crtbegin.c',
            'crtend.c'}
    here = {os.path.splitext(f)[0] for f in os.listdir(b + '/x86_64')}
    rt = [f for f in glob_all(b, '*.c', 'x86_64/*.S', 'x86_64/*.c') if f not in skip and
          not (os.path.dirname(f) == '' and os.path.splitext(f)[0] in here) and not re.search('bf|aarch64|arm|riscv|chkstk', f)]
    r['libcompiler_rt'] = objs('rt', b, rt, f'{COMMON} -I{b} {SYSINC} -fno-builtin -DVISIBILITY_HIDDEN=0')
    return r


def libcxx():
    l = SRC + '/llvm'
    flags = (f'{COMMON} -nostdinc++ -isystem {SDK}/usr/include/c++/v1 -I{l}/libcxx/src -I{l}/libcxxabi/include -I{l}/libcxxabi/src -I{l}/libc '
             f'{SYSINC} -std=c++23 -faligned-allocation -fvisibility-inlines-hidden ')
    shared = '-DLIBCXX_BUILDING_LIBCXXABI -D_LIBCPP_REMOVE_TRANSITIVE_INCLUDES '
    cxx = [f for f in glob_all(l + '/libcxx/src', '*.cpp', 'filesystem/*.cpp', 'ryu/*.cpp', 'support/runtime/*.cpp', 'pstl/libdispatch.cpp')
           if not re.search('int128_builtins|new_handler|/exception_|new.cpp$', f)]
    abi = [f for f in glob_all(l + '/libcxxabi/src', '*.cpp', 'vendor/apple/*.cpp') if not re.search('noexception|thread_atexit', f)]
    d = '-D_LIBCPP_BUILDING_LIBRARY '
    a = '-D_LIBCXXABI_BUILDING_LIBRARY -D_LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS '
    r = {'libc++': objs('cxx', l + '/libcxx/src', cxx, flags + d + shared),
         'libc++abi': objs('cxxabi', l + '/libcxxabi/src', abi, flags + a)}
    # What dyld links: no exceptions, no RTTI
    abi = [f for f in abi if not re.search('cxa_exception|cxa_personality|private_typeinfo|vendor', f)] + ['cxa_noexception.cpp']
    s = '-fno-exceptions -D_LIBCPP_NO_EXCEPTIONS -D_LIBCXXABI_NO_EXCEPTIONS -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS '
    archive('libc++_dyld.a', objs('cxx-dyld', l + '/libcxx/src', cxx, flags + d + shared + s) +
            objs('cxxabi-dyld', l + '/libcxxabi/src', abi, flags + a + s))
    return r


def dyld():
    d = SRC + '/dyld'
    inc = (f'-iquote {d}/dyld -iquote {d}/common -iquote {d}/mach_o -iquote {d}/libdyld -iquote {d}/lsl -iquote {d}/include -iquote {d}/include/mach-o '
           f'-iquote {d}/libdyld_introspection -iquote {d}/cache_builder -iquote {d}/other-tools -iquote {GEN}/dyld')
    # As dyld's generate-cache-config-header.sh and prebuilt-loader-hash.sh make them. There is no
    # shared cache and no prebuilt loader here, so any version number does.
    region = open(XNU + '/osfmk/mach/shared_region.h').read()
    write(GEN + '/dyld/dyld_cache_config.h', ''.join(
        f'#define {a}_SHARED_REGION_{"START" if w == "BASE" else w} {v}\n'
        for w, a, v in re.findall(r'#define\s+SHARED_REGION_(BASE|SIZE)_(X86_64|ARM|ARM64|ARM64_32)\s+(\S+)', region)))
    write(GEN + '/dyld/PrebuiltLoader_version.h', '#define PREBUILTLOADER_VERSION 0x13233000\n')
    flags = (f'{COMMON} {inc} -isystem {SDK}/usr/include/c++/v1 {SYSINC} -DDYLD_VERSION=1323.3 '
             '-D_LIBCPP_NO_EXCEPTIONS=1 -fblocks %s')
    cxx = '-include fcntl.h -std=c++20 -fno-exceptions -fno-rtti -fvisibility-inlines-hidden '
    pj = Project(d + '/dyld.xcodeproj')

    write(GEN + '/dyld/Fixup.h', '#include "Fixups.h"\n')      # its name inside Apple
    # Only the arm64 part, removed from the published source, declared this one
    loh = patched(d + '/mach_o/LinkerOptimizationHints.cpp', ('return std::move(lohErr);', 'return Error::none();'))

    def build(name, target, defs, skip=''):
        src = [x for x in pj.sources(target) if not x[0].endswith('.h') and not (skip and re.search(skip, x[0]))]
        c = [x for x in src if x[0].endswith(('.c', '.s'))]
        src = [(loh, '') if x[0].endswith('LinkerOptimizationHints.cpp') else x for x in src]
        return (objs(name, d, [x for x in src if x not in c], flags % defs + ' ' + cxx) + objs(name, d, c, flags % defs + ' -std=gnu2x'))

    macho = 'libmach_o'
    return {'dyld': build('dyld', 'dyld', '-DBUILDING_DYLD=1') + build('dyld-macho', macho, '-DBUILDING_DYLD=1'),
            'libdyld': build('libdyld', 'libdyld.dylib', '-DBUILDING_LIBDYLD=1') + build('libdyld-macho', macho, '-DBUILDING_LIBDYLD=1')}


def libasl():
    a = SRC + '/syslog/libsystem_asl.tproj'
    m = mig(SRC + '/syslog/aslcommon/asl_ipc.defs', 'asl_ipc', f'-I{SRC}/syslog/aslcommon')
    f = f'{COMMON} -I{a}/include -I{SRC}/syslog/aslcommon -I{GEN}/mig-user {SYSINC}'
    return objs('asl', a + '/src', glob_all(a + '/src', '*.c'), f, '|| ' + m[2]) + objs('asl', '/', [m[0]], f)


def libmacho():
    c = SRC + '/cctools'
    return objs('macho', c + '/libmacho', glob_all(c + '/libmacho', '*.c'), f'{COMMON} -D__DYNAMIC__ -I{c}/include {SYSINC}')


def libm():
    m = SRC + '/Libm/Source'
    pj = Project(SRC + '/Libm/Libm.xcodeproj')
    os.makedirs(GEN + '/libm', exist_ok=True)
    for n, t in (('xmmLibm_Prefix.h', 'Intel/xmmLibm_prefix.h'), ('fenv_private.h', 'PowerPC/fenv_private.h'),
                 ('math_private.h', 'ARM/math_private.h')):
        write(f'{GEN}/libm/{n}', f'#include "{m}/{t}"\n')
    frexp = patched(m + '/Intel/frexp.s', ('movsxw', 'movswl'))
    src = [frexp if p.endswith('/frexp.s') else p[7:] for p, x in pj.sources('Libm.a') if p.startswith('Source/Intel/')]
    flags = f'{COMMON} -I{m}/Intel -I{m} -I{GEN}/libm {SYSINC} -fno-builtin -msse3'
    # Once a library of its own; its files hold back half of what they have otherwise
    common = [p[7:] for p, x in pj.sources('libmathCommon.o') if p.startswith('Source/Intel/') and 'remquol' not in p]
    return objs('m', m, src, flags) + objs('m-common', m, common, flags + ' -DBUILDING_FOR_CARBONCORE_LEGACY=1')


# ---- Linking -----------------------------------------------------------------

LD = (f'{BIN}/ld -arch x86_64 -platform_version macos 26.0 26.0 -syslibroot {SDK} -adhoc_codesign '
      '-x')
EMPTY = 'commonCrypto system_coreservices system_dnssd cache system_featureflags quarantine keymgr'.split()


def aliases(path):
    return f'-alias_list {SRC}/{path}'


def link(libs):
    """The parts of libSystem need each other, so each is linked twice: first with
    what it lacks left open, then against the results of the first round."""
    kernel = open(XNU + '/libkern/mochi/mochi_crypto.c').read()
    write(GEN + '/stubs/digests.inc', kernel[kernel.index('/* ---- Digests'):kernel.index('/* ---- HMAC')])
    stand = f'{COMMON} -I{GEN}/stubs {SYSINC}'
    libs = dict(libs)
    for n in ('xpc', 'system_trace', 'system_sandbox', 'corecrypto', 'system_sanitizers', 'system_configuration'):
        libs['lib' + n] = objs('stubs', HERE + '/stubs', [f'{n}.c'], stand)
    for n in EMPTY:
        libs['lib' + n] = objs('stubs', HERE + '/stubs', ['empty.c'], stand)
    extra = {
        'libsystem_m': aliases('Libm/Exports/libmathCommonIntel.alias'),
        'libsystem_c': aliases('Libc/xcodescripts/alias.list'),
        'libsystem_platform': aliases('libplatform/xcodeconfig/libplatform.aliases'),
        'libsystem_pthread': aliases('libpthread/xcodescripts/pthread.aliases'),
        'libdispatch': aliases('libdispatch/xcodeconfig/libdispatch.aliases') +
                       f' -interposable_list {SRC}/libdispatch/xcodeconfig/libdispatch.interposable',
        'libsystem_malloc': f'-interposable_list {SRC}/libmalloc/xcodeconfig/interposable.list',
        'libdyld': "-dead_strip -unexported_symbol '__ZNSt3*' -unexported_symbol '__Zn*' -unexported_symbol '__Zd*'",
    }
    dyld_objs = libs.pop('dyld')
    cxx = {n: libs.pop(n) for n in ('libc++', 'libc++abi')}
    one, two = OUT + '/link1', OUT + '/root'
    names = sorted(libs)
    first = {n: f'{one}/{n}.dylib' for n in names}

    def dylib(out_, install, o, flags, deps=()):
        out.append(f'build {out_}: dylib {" ".join(q(x) for x in dict.fromkeys(o))} | {" ".join(deps)}\n'
                   f'  install = {install}\n  flags = {flags}\n')
        return out_

    final = []
    for n in names:
        o, inst, e = list(libs[n]), f'/usr/lib/system/{n}.dylib', extra.get(n, '') + ' -umbrella System'
        if n == 'libsystem_platform':
            o += objs('stubs', HERE + '/stubs', ['ffs.c'], stand)
        if n == 'libdyld':
            o += objs('stubs', HERE + '/stubs', ['availability.c'], stand)
            o += [f'{OUT}/lib/libc++_dyld.a']
        plat = [first['libsystem_platform']] if n == 'libsystem_c' else []      # whose functions it exports again
        dylib(first[n], inst, o, f'{e} {" ".join(plat)} -undefined dynamic_lookup -not_for_dyld_shared_cache {HERE}/stubs/none.tbd', plat)      # ld wants some library
        up = ' '.join(f'-upward_library {first[m]}' for m in names if m != n)
        final.append(dylib(f'{two}{inst}', inst, o, f'{e} -dead_strip_dylibs {up}', first.values()))
    init = objs('Libsystem', SRC + '/Libsystem', ['init.c', 'CompatibilityHacks.c'],
                f'{COMMON} {SYSINC} -DHAVE_SYSTEM_SANITIZERS=1 -DCURRENT_VARIANT_normal=1')
    sysdeps = [f'{two}/usr/lib/system/{n}.dylib' for n in names]
    libsystem = dylib(two + '/usr/lib/libSystem.B.dylib', '/usr/lib/libSystem.B.dylib', init,
                      ' '.join(f'-reexport_library {x}' for x in sysdeps), sysdeps)
    abi = dylib(two + '/usr/lib/libc++abi.dylib', '/usr/lib/libc++abi.dylib', cxx['libc++abi'], libsystem, [libsystem])
    cpp = dylib(two + '/usr/lib/libc++.1.dylib', '/usr/lib/libc++.1.dylib', cxx['libc++'],
                f'-reexport_library {abi} {libsystem}', [libsystem, abi])
    rt = archive('libcompiler_rt.a', libs['libcompiler_rt'])
    o = dyld_objs + objs('dyld-support', HERE + '/stubs', ['dyld_support.c', 'corecrypto.c'], stand + ' -DBUILDING_DYLD=1')
    a = [f'{OUT}/lib/{x}' for x in ('libc++_dyld.a', 'libc_dyld.a', 'libplatform.a', 'libpthread.a', 'libsystem_kernel.a')] + [rt]
    out.append(f'build {two}/usr/lib/dyld: dyld {" ".join(q(x) for x in o)} | {" ".join(a)}\n  libs = {" ".join(a)}\n')
    links = []
    for name, to in (('libSystem', 'libSystem.B'), ('libc', 'libSystem.B'), ('libm', 'libSystem.B'), ('libpthread', 'libSystem.B'),
                     ('libdl', 'libSystem.B'), ('libinfo', 'libSystem.B'), ('libpoll', 'libSystem.B'), ('libproc', 'libSystem.B'),
                     ('libdbm', 'libSystem.B'), ('libc++', 'libc++.1')):
        links.append(f'{two}/usr/lib/{name}.dylib')
        out.append(f'build {links[-1]}: symlink | {two}/usr/lib/{to}.dylib\n  to = {to}.dylib\n')
    links.append(f'{SDK}/usr/lib')              # so that the headers and the libraries make a complete SDK
    out.append(f'build {links[-1]}: symlink | {SDK}/.done\n  to = {two}/usr/lib\n')
    out.append(f'build pass1: phony {" ".join(first.values())}\n')
    out.append(f'build root: phony {" ".join(final)} {libsystem} {cpp} {two}/usr/lib/dyld {" ".join(links)}\ndefault root\n')


def main():
    out.append(f'''ninja_required_version = 1.7
rule cc
  command = {BIN}/clang $flags -MMD -MF $out.d -c $in -o $out
  depfile = $out.d
  deps = gcc
  description = CC $out
rule cxx
  command = {BIN}/clang++ $flags -MMD -MF $out.d -c $in -o $out
  depfile = $out.d
  deps = gcc
  description = C++ $out
rule ar
  command = rm -f $out && {BIN}/libtool -static -no_warning_for_no_symbols -o $out $in
rule mig
  command = cd $dir && MIGCC={BIN}/clang {BIN}/mig -arch x86_64 -novouchers -isysroot {SDK} -I{PRIV} -I{SDK}/usr/local/include -I{SDK}/usr/include -DKOBJECT_SERVER $extra -user $name""User.c -server $name""Server.c -header $name.h -sheader $name""Server.h $in >/dev/null
rule dylib
  command = {LD} -dylib -install_name $install -current_version 1356 -compatibility_version 1 $flags -o $out $in
rule symlink
  command = ln -sfn $to $out
rule dyld
  command = {LD} -dead_strip -dylinker -dylinker_install_name /usr/lib/dyld -e __dyld_start -exported_symbol __dyld_start -exported_symbol _lldb_image_notifier -exported_symbol _dyld_all_image_infos -no_inits -fixup_chains -data_const -dirty_data_list {SRC}/dyld/dyld/dyld.dirty -section_order __TPRO_CONST __data:__allocator -o $out $in $libs
rule sdk
  command = {HERE}/sysroot.py && touch $out
build {SDK}/.done: sdk | {HERE}/sysroot.py {' '.join(f for f in glob.glob(HERE + '/include/**', recursive=True) if os.path.isfile(f))}
''')
    os.makedirs(GEN + '/mig', exist_ok=True)
    os.makedirs(GEN + '/mig-user', exist_ok=True)
    os.makedirs(OUT + '/lib', exist_ok=True)
    libs = {'libsystem_kernel': libsyscall(), 'libsystem_platform': libplatform(), 'libsystem_pthread': libpthread()}
    libs['libsystem_c'], libs['libsystem_darwin'], libs['libsystem_collections'] = libc()
    libs['libsystem_malloc'], libs['libdispatch'], libs['libsystem_m'] = libmalloc(), libdispatch(), libm()
    libs.update(small())
    libs.update(libcxx())
    libs.update(dyld())
    libs['libsystem_asl'], libs['libmacho'] = libasl(), libmacho()
    for n, o in libs.items():
        out.append(f'build {n}: phony {" ".join(q(x) for x in dict.fromkeys(o))}\n')
    link(libs)
    path = OUT + '/build.ninja'
    text = ''.join(out)
    if not os.path.exists(path) or open(path).read() != text:
        open(path, 'w').write(text)
    os.execvp('ninja', ['ninja', '-C', OUT, *sys.argv[1:]])


main()
