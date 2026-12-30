#!/usr/bin/env python3
"""Mochi: boots the system in QEMU and checks it, inside and out.

  mochi/test.py [name...]       run the named tests, or all of them
  mochi/test.py --list

Each test gets a new disk image. After the guest shuts down, e2fsck and debugfs
check what the kernel's ext4 driver wrote.
"""
import concurrent.futures, os, re, socket, subprocess, sys, tempfile, time

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(TOP, 'BUILD')
KERNEL = os.path.join(BUILD, 'obj', os.environ.get('KERNEL_CONFIG', 'RELEASE') + '_X86_64', 'kernel')
os.environ['PATH'] += ':/usr/sbin:/sbin'
PROMPT = r'mochi:\S*# $'


class Guest:
    def __init__(self, dir, disks, args='', cpus=1, mem=1024):
        self.log = b''
        path = os.path.join(dir, 'console')
        server = socket.socket(socket.AF_UNIX)
        server.bind(path)
        server.listen(1)
        server.settimeout(20)
        cmd = ['qemu-system-x86_64', '-machine', 'q35', '-cpu', os.environ.get('CPU', 'Penryn'),
               '-smp', str(cpus), '-m', str(mem), '-display', 'none', '-no-reboot',
               '-serial', 'unix:' + path, '-kernel', os.path.join(BUILD, 'mochi/mochi-boot.elf'),
               '-initrd', KERNEL, '-append', 'serial=3 rd=disk0 ' + args]
        for d in disks:
            cmd += ['-drive', f'file={d},format=raw,if=virtio']
        self.proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL)
        self.sock = server.accept()[0]
        server.close()

    @property
    def text(self):
        return self.log.decode(errors='replace').replace('\r', '')

    def wait(self, pattern, timeout, start=0):
        """Waits for a pattern in the output after `start`."""
        end = time.time() + timeout
        while True:
            m = re.search(pattern, self.text[start:], re.M)
            if m:
                return m
            if 'panic(' in self.text:
                raise AssertionError('kernel panic')
            self.sock.settimeout(max(0.01, end - time.time()))
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                raise AssertionError(f'no {pattern!r} within {timeout} s')
            if not data:
                raise AssertionError(f'the machine stopped before {pattern!r}')
            self.log += data

    def sh(self, command, timeout=30):
        """Runs one shell command; returns what it printed."""
        start = len(self.text)
        self.sock.sendall(command.encode() + b'\n')
        self.wait(PROMPT, timeout, start)
        out = self.text[start:].split('\n')
        return '\n'.join(out[1:-1])

    def finish(self, timeout=60):
        """Waits until the guest has switched the machine off."""
        end = time.time() + timeout
        while time.time() < end:
            self.sock.settimeout(1)
            try:
                data = self.sock.recv(65536)
                self.log += data
                if not data:
                    break
            except socket.timeout:
                pass
            if 'panic(' in self.text:
                raise AssertionError('kernel panic')
        assert time.time() < end, f'did not power off within {timeout} s'
        assert self.proc.wait(5) == 0, 'QEMU failed'

    def close(self):
        self.proc.kill()
        self.proc.wait()
        self.sock.close()


def image(dir, name='root.img', size='128M', *opts):
    path = os.path.join(dir, name)
    subprocess.run([os.path.join(TOP, 'mochi/build-rootfs.sh'), path, size, *opts],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    return path


def tool(*cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def fsck(path):
    r = tool('e2fsck', '-f', '-n', path)
    assert r.returncode == 0, f'e2fsck found errors:\n{r.stdout[-3000:]}{r.stderr}'
    state = re.search(r'Filesystem state: +(.*)', tool('dumpe2fs', '-h', path).stdout)[1]
    assert state == 'clean', f'the volume was left "{state}"'


def cat(path, name):
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, 'f')
        r = tool('debugfs', '-R', f'dump {name} {out}', path)
        assert os.path.exists(out), r.stderr
        with open(out, 'rb') as f:
            return f.read()


def pattern(n, s):
    return bytes(((((i + s) & 0xffffffffffffffff) * 2654435761 & 0xffffffff) >> 24) for i in range(n))


def run_selftest(dir, cpus, *mkfs, size='128M', args=''):
    img = image(dir, 'root.img', size, *mkfs)
    g = Guest(dir, [img], 'mochitest ' + args, cpus)
    try:
        g.wait(r'^launchd: selftest ended.*$', 280)
        lines = '\n'.join(re.findall(r'^(?:selftest: FAIL|    line|    free).*$', g.text, re.M))
        m = re.search(r'selftest: (\d+) of (\d+) passed', g.text)
        assert m and m[1] == m[2], 'in the guest:\n' + lines
        g.finish()
    except AssertionError as e:
        raise AssertionError(f'{e}\n--- console:\n' + g.text[-1500:])
    finally:
        g.close()
    fsck(img)
    # What the guest wrote, as e2fsprogs reads it.
    assert cat(img, '/private/var/selftest/big') == pattern(3 << 20, 7)
    assert cat(img, '/private/var/selftest/mapped') == pattern(300000, 5)
    assert cat(img, '/private/var/selftest/append') == b'0123456789' * 100
    names = tool('debugfs', '-R', 'ls -p /private/var/selftest/many', img).stdout
    n = len(re.findall(r'^/[1-9]\d*/.*file-with-a-longer-name-', names, re.M))    # /0/: deleted
    assert n == 150, f'{n} names'
    info = tool('debugfs', '-R', 'stat /private/var/selftest/two', img).stdout
    assert re.search(r'Mode: +04751', info) and re.search(r'User: +70000 +Group: +80000', info), info
    return m[0]


def test_selftest(dir):
    """The self-test on one CPU, 4 KB blocks"""
    return run_selftest(dir, 1)


def test_selftest_smp(dir):
    """The self-test on four CPUs"""
    return run_selftest(dir, 4)


def test_selftest_1k(dir):
    """The self-test with 1 KB blocks, 128-byte inodes and no checksums"""
    return run_selftest(dir, 2, '-b', '1024', '-I', '128', '-O', '^metadata_csum,^64bit',
                        args='small-inodes')


def test_shell(dir):
    """Typing at the console; what is written survives a restart"""
    img = image(dir)
    g = Guest(dir, [img], cpus=2)
    try:
        g.wait(PROMPT, 60)
        assert 'Mochi: XNU, booted from ext4' in g.text
        assert g.sh('echo one two | wc') .split() == ['1', '2', '8']
        assert re.search(r'(?m)^Darwin mochi 25\.\d.* x86_64$', g.sh('uname -a')), 'uname'
        assert re.search(r' on / \(ext4, read-write\)', g.sh('mount')), 'mount'
        assert re.search(r'^ +1 +0 +0 launchd', g.sh('ps'), re.M), 'ps'
        assert '/dev' in g.sh('df')
        assert set(g.sh('ls /').split()) >= set('Applications Library System Users Volumes bin cores dev '
                                                'etc opt private sbin tmp usr var'.split()), 'layout'
        assert re.search(r'ProductName:\s+Mochi', g.sh('sw_vers')), 'sw_vers'
        assert g.sh('cd /etc; pwd; cd') == '/private/etc'
        assert 'root:*:0:0:' in g.sh('cat /etc/passwd')
        assert re.search(r'^drwxrwxrwt .* tmp$', g.sh('ls -la /private'), re.M), '/tmp mode'
        g.sh('mkdir /var/root/keep; echo it is still here > /var/root/keep/file; ls -la /bin > /var/root/keep/list')
        assert 'command not found' in g.sh('nonsense')
        g.sock.sendall(b'halt\n')
        g.finish()
    except AssertionError as e:
        raise AssertionError(f'{e}\n--- console:\n' + g.text[-1500:])
    finally:
        g.close()
    fsck(img)
    assert cat(img, '/private/var/root/keep/file') == b'it is still here\n'
    os.unlink(os.path.join(dir, 'console'))
    g = Guest(dir, [img], cpus=2)
    try:
        g.wait(PROMPT, 60)
        assert g.sh('cat /var/root/keep/file') == 'it is still here'
        g.sock.sendall(b'reboot\n')
        g.finish()
    except AssertionError as e:
        raise AssertionError(f'{e}\n--- console:\n' + g.text[-1500:])
    finally:
        g.close()
    fsck(img)


def test_volumes(dir):
    """Mounting other volumes: Linux-made trees, read-only cases, bad ones"""
    src = os.path.join(dir, 'src')
    os.makedirs(src + '/deep/er')
    for i in range(3000):                       # enough for a hashed directory
        open(f'{src}/deep/name-{i:05}', 'w').write(f'{i}\n')
    open(src + '/deep/er/data', 'wb').write(pattern(500000, 3))
    disks = [image(dir)]
    def extra(name, *opts):
        p = os.path.join(dir, name)
        r = tool('mkfs.ext4', '-q', '-F', '-d', src, *opts, p, '32M')
        assert r.returncode == 0, r.stderr
        disks.append(p)
        return p
    hashed = extra('hashed.img')
    assert tool('e2fsck', '-f', '-y', '-D', hashed).returncode in (0, 1)
    assert 'Flags: 0x81000' in tool('debugfs', '-R', 'stat /deep', hashed).stdout, 'not hashed'
    dirty = extra('dirty.img')
    tool('debugfs', '-w', '-R', 'feature needs_recovery', dirty)
    corrupt = extra('corrupt.img')
    with open(corrupt, 'r+b') as f:             # one bit of the superblock
        f.seek(1024 + 0x78)
        f.write(b'X')
    g = Guest(dir, disks)
    try:
        g.wait(PROMPT, 60)
        assert g.sh('mkdir /Volumes/data; mount /dev/disk1 /Volumes/data; ls /Volumes/data/deep | wc').split('\n')[-1].split()[0] == '3001'
        assert g.sh('cat /Volumes/data/deep/name-02345') == '2345'
        assert g.sh('rm /Volumes/data/deep/name-00007; echo new > /Volumes/data/deep/new; cp /Volumes/data/deep/er/data /Volumes/data/copy') == ''
        assert g.sh('ls /Volumes/data/deep | wc').split('\n')[-1].split()[0] == '3001'
        assert g.sh('umount /Volumes/data; ls /Volumes/data') == ''
        assert 'Read-only file system' in g.sh('mount /dev/disk2 /Volumes/data')
        assert g.sh('mount -r /dev/disk2 /Volumes/data; cat /Volumes/data/deep/name-00001').split('\n')[-1] == '1'
        assert 'Read-only file system' in g.sh('echo x > /Volumes/data/x')
        assert g.sh('umount /Volumes/data; echo $?') == '0'
        assert 'Invalid argument' in g.sh('mount /dev/disk3 /Volumes/data')
        g.sock.sendall(b'halt\n')
        g.finish()
    except AssertionError as e:
        raise AssertionError(f'{e}\n--- console:\n' + g.text[-1500:])
    finally:
        g.close()
    for p in disks[:2]:
        fsck(p)
    assert cat(hashed, '/copy') == pattern(500000, 3)
    assert cat(hashed, '/deep/new') == b'new\n'


def test_dynamic(dir):
    """dyld and libSystem: dynamically linked C and C++ programs, on two CPUs"""
    assert os.path.exists(os.path.join(BUILD, 'darwin/tests/dyntest')), 'run mochi/darwin/build.sh first'
    img = image(dir)
    g = Guest(dir, [img], cpus=2)
    try:
        g.wait(PROMPT, 60)
        out = g.sh('/usr/libexec/dyntest; echo status $?', 120)
        m = re.search(r'dyntest: (\d+) checks, 0 failures', out)
        assert m and 'status 0' in out, 'dyntest'
        assert ' 0 failures' in g.sh('/usr/libexec/cxxtest', 60), 'cxxtest'
        out = g.sh('DYLD_PRINT_LIBRARIES=1 /usr/libexec/cxxtest')
        for lib in 'libSystem.B', 'libc++.1', 'system/libsystem_c', 'system/libdyld':
            assert f'/usr/lib/{lib}.dylib' in out, lib + ' not loaded'
        g.sock.sendall(b'halt\n')
        g.finish()
    except AssertionError as e:
        raise AssertionError(f'{e}\n--- console:\n' + g.text[-2500:])
    finally:
        g.close()
    fsck(img)
    return m[0]


TESTS = {k[5:]: v for k, v in list(globals().items()) if k.startswith('test_')}


def run(name):
    start = time.time()
    with tempfile.TemporaryDirectory(prefix='mochi-') as d:
        try:
            note, ok = TESTS[name](d) or '', True
        except (AssertionError, subprocess.CalledProcessError, OSError) as e:
            note, ok = f'{e}', False
    return name, ok, note, time.time() - start


def main():
    names = sys.argv[1:] or list(TESTS)
    if names == ['--list']:
        for n, f in TESTS.items():
            print(f'{n:14} {f.__doc__}')
        return 0
    failed = 0
    jobs = int(os.environ.get('JOBS', max(1, (os.cpu_count() or 2) // 2)))
    subprocess.run(['make', '-s', '-C', os.path.join(TOP, 'mochi/userland'),
                    'OUT=' + os.path.join(BUILD, 'mochi/userland')], check=True, stderr=subprocess.DEVNULL)
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for f in concurrent.futures.as_completed([pool.submit(run, n) for n in names]):
            name, ok, note, secs = f.result()
            failed += not ok
            print(f'{"PASS" if ok else "FAIL"} {name} ({secs:.0f} s) {note}', flush=True)
    print(f'{len(names) - failed} of {len(names)} passed')
    return failed != 0


if __name__ == '__main__':
    sys.exit(main())
