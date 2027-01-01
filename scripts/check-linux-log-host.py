#!/usr/bin/env python3
"""Host-only checks of the Linux log reader using fake sysfs and sparse regular files.

Exercises the actual init helpers/read block and generated serial commands. No
mounts, device access, reader boot, QEMU or production image build is performed.
"""
import argparse
import gzip
import hashlib
import importlib.util
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
INIT = (ROOT / 'package/linux-log/init').read_text()
HELPERS = INIT.split('# Partition selection helpers.', 1)[1].split('# End partition selection helpers.', 1)[0]
HELPERS = HELPERS[HELPERS.index('\nLC_ALL=C'):]
READ = INIT.split('# Wait only for the exact selected PARTNAME.', 1)[1].split('say "ready: shell', 1)[0]
READ = READ[READ.index('\nif root_partition_arg;'):]
spec = importlib.util.spec_from_file_location('reader', ROOT / 'scripts/read-sheng-log.py')
reader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(reader)


def export_blob(label):
    path, data = b'from.txt', label.encode()
    raw = (b'M2VCACH1' + struct.pack('<I', 1) + b'/' + struct.pack('<I', 1) +
           struct.pack('<IIIIQ', len(path), 0o644, 0, 0, len(data)) + path + data)
    return b'SHEXR001' + struct.pack('<II', len(raw), 0) + raw


def log_window(label, export=False, first=0, export_bytes=None, below=8):
    window = bytearray(reader.LOG_BLOCKS * reader.BLOCK)
    message = label.encode() + b'\n'
    fields = (b'SHLOG001', 4, 152, 0x1234, 0, reader.LOG_BLOCKS, 1, 32, len(message),
              33, 16, (reader.LOG_BLOCKS - 33) // 16, 1, 2, 1, 0, 1, 0, 2, label.encode())
    window[:reader.HEADER.size] = reader.HEADER.pack(*fields)
    at = reader.HEADER.size
    size = len(export_blob(label)) if export else 0
    if export_bytes is not None:
        size = export_bytes
    window[at:at + reader.EXPORT.size] = reader.EXPORT.pack(first, below, size, 1)
    at += reader.EXPORT.size
    window[at:at + reader.EXPORT3.size] = reader.EXPORT3.pack(below)
    at += reader.EXPORT3.size
    window[at:at + reader.DIAG4.size] = reader.DIAG4.pack(4, len(export_blob(label + '-diag')) if export else 0)
    window[reader.BLOCK:reader.BLOCK + len(message)] = message
    slot = f'#slot 0 tag={label}\n'.encode()
    window[33 * reader.BLOCK:33 * reader.BLOCK + len(slot)] = slot
    return bytes(window)


class FakeLinux:
    def __init__(self, root):
        self.root = root
        self.block = root / 'sys/class/block'
        for path in (self.block, root / 'dev', root / 'run', root / 'proc'):
            path.mkdir(parents=True, exist_ok=True)
        self.cmdline('console=tty0')
        self.calls = root / 'dd-calls'
        self.calls.write_text('')

    def cmdline(self, value):
        (self.root / 'proc/cmdline').write_text(value + '\n')

    def partition(self, device, name, sectors=None, window=None, export=False):
        entry = self.block / device
        entry.mkdir()
        (entry / 'uevent').write_text(f'DEVNAME={device}\nPARTNAME={name}\n')
        (entry / 'size').write_text(str(sectors if sectors is not None else (reader.LOG_BLOCKS + 16) * 8) + '\n')
        path = self.root / 'dev' / device
        blocks = reader.LOG_BLOCKS + 16
        with path.open('wb') as stream:
            stream.truncate(blocks * reader.BLOCK)
            stream.seek((blocks - reader.LOG_BLOCKS) * reader.BLOCK)
            stream.write(window or log_window(name, export=export))
            if export:
                stream.seek((blocks - reader.LOG_BLOCKS - 8) * reader.BLOCK)
                stream.write(export_blob(name))
                stream.seek((blocks - reader.LOG_BLOCKS - 8 + 4) * reader.BLOCK)
                stream.write(export_blob(name + '-diag'))
        return path

    def translated(self, code):
        for prefix in ('/sys/class/block', '/proc/cmdline', '/run/', '/dev/'):
            code = code.replace(prefix, str(self.root) + prefix)
        return code

    def execute(self, code, fail_dd=False):
        dd = shlex.quote(shutil.which('dd'))
        wrapper = ('dd() { printf "%s\\n" "$*" >> ' + shlex.quote(str(self.calls)) + '; ' +
                   ('return 1;' if fail_dd else f'command {dd} "$@";') + ' };\n')
        return subprocess.run(['/bin/sh', '-c', wrapper + self.translated(code)],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=20)

    def init(self, fail_dd=False):
        preamble = ('L=/run/reader.log\n'
                    'say() { printf "%s\\n" "$*"; }\n'
                    'sleep() { :; }\nseq() { printf "1\\n"; }\n')
        return self.execute(preamble + HELPERS + READ, fail_dd)

    def reads(self):
        return [line for line in self.calls.read_text().splitlines() if line.startswith('if=' + str(self.root / 'dev') + '/')]


class FakeShell:
    def __init__(self, linux):
        self.linux = linux
        self.closed = False
        self.pulled = []
        self.sent = []
        self.port = self

    def send(self, text):
        self.sent.append(text)

    def close(self):
        self.closed = True

    def run(self, command, timeout=120):
        return self.linux.execute(command).stdout.encode().strip()

    def pull(self, path, timeout=120, retries=6):
        self.pulled.append(path)
        return gzip.compress(Path(self.linux.translated(path)).read_bytes(), mtime=0)


class ReaderTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='sheng-linux-log-host-')
        self.root = Path(self.tmp.name)
        self.linux = FakeLinux(self.root)

    def tearDown(self):
        self.tmp.cleanup()

    def fetch(self, name='userdata', reboot=False):
        shell = FakeShell(self.linux)
        self.shell = shell
        with patch.object(reader, 'Shell', return_value=shell):
            result = reader.fetch('fake-port', self.root / 'out', reboot, root_partition=name)
        self.assertTrue(shell.closed)
        return result

    def test_name_contract_python_and_init(self):
        good = ['userdata', 'unixnu', 'A', 'Root_2-x', 'a' * 31]
        bad = ['', '1unixnu', '123', '-root', '_root', 'a' * 32, 'unix.nu', '../userdata', 'a/b',
               'a b', 'a\nb', 'a\tb', 'a*', 'a?', 'a$', "a'", 'a"', 'a;id', 'a=b', 'ünixnu', 'aé', 'aı']
        for name in good + bad:
            with self.subTest(name=name):
                if name in good:
                    self.assertEqual(reader.root_partition_name(name), name)
                else:
                    with self.assertRaises(argparse.ArgumentTypeError):
                        reader.root_partition_name(name)
                result = self.linux.execute('say() { :; };\n' + HELPERS + '\nroot_partition_name ' + shlex.quote(name))
                self.assertEqual(result.returncode == 0, name in good, result.stderr)

    def test_cmdline_contract(self):
        self.assertEqual(reader.root_partition_from_cmdline('console=tty0'), 'userdata')
        self.assertEqual(reader.root_partition_from_cmdline('ufs-root-partition=unixnu console=tty0'), 'unixnu')
        bad = ['ufs-root-partition', 'ufs-root-partition=', 'ufs-root-partition=123',
               'ufs-root-partition=../userdata', 'ufs-root-partition=ünixnu',
               'ufs-root-partition=unixnu ufs-root-partition=unixnu',
               'ufs-root-partition=unixnu ufs-root-partition=userdata',
               'ufs-root-partition=unixnu ufs-root-partition']
        self.linux.partition('sda1', 'userdata')
        for cmdline in bad:
            with self.subTest(cmdline=cmdline):
                with self.assertRaises(SystemExit):
                    reader.root_partition_from_cmdline(cmdline)
                self.linux.cmdline(cmdline)
                self.linux.init()
                self.assertEqual(self.linux.reads(), [])
                self.assertFalse((self.root / 'run/log.bin').exists())

    def test_init_defaults_to_userdata(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu')
        result = self.linux.init()
        self.assertIn('root-partition=userdata', result.stdout)
        self.assertEqual((self.root / 'run/log.bin').read_bytes(), log_window('userdata'))
        self.assertEqual(len(self.linux.reads()), 1)
        self.assertIn('/dev/sda1 ', self.linux.reads()[0])

    def test_init_exact_unixnu_with_userdata_present(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu')
        self.linux.cmdline('ufs-root-partition=unixnu')
        result = self.linux.init()
        self.assertIn('root-partition=unixnu', result.stdout)
        self.assertEqual((self.root / 'run/log.bin').read_bytes(), log_window('unixnu'))
        self.assertIn('/dev/sda2 ', self.linux.reads()[0])

    def test_missing_target_no_fallback(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu-copy')
        self.linux.partition('sda3', 'Unixnu')
        self.linux.cmdline('ufs-root-partition=unixnu')
        self.assertIn('not found', self.linux.init().stdout)
        with self.assertRaises(SystemExit):
            self.fetch('unixnu')
        self.assertTrue(self.shell.closed)
        self.assertEqual(self.shell.pulled, [])
        self.assertEqual(self.linux.reads(), [])

    def test_missing_cmdline_refused(self):
        self.linux.partition('sda1', 'userdata')
        (self.root / 'proc/cmdline').unlink()
        self.assertIn('cannot read cmdline', self.linux.init().stdout)
        with self.assertRaisesRegex(SystemExit, 'cmdline could not be read'):
            self.fetch()
        self.assertTrue(self.shell.closed)
        self.assertEqual(self.shell.pulled, [])
        self.assertEqual(self.linux.reads(), [])

    def test_duplicate_targets_refused(self):
        for name in ('userdata', 'unixnu'):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                linux = FakeLinux(Path(tmp))
                linux.partition('sda1', name)
                linux.partition('sdb1', name)
                linux.cmdline('ufs-root-partition=' + name)
                self.assertIn('duplicate PARTNAME', linux.init().stdout)
                command = reader.partition_read_command(name, 'log', reader.LOG_BLOCKS, reader.LOG_BLOCKS)
                self.assertIn('ROOT_ERROR', linux.execute(command).stdout)
                self.assertEqual(linux.reads(), [])

    def test_capacity_rejections(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu')
        self.linux.cmdline('ufs-root-partition=unixnu')
        for sectors in ('', '0', '65528', '65535', '65537', '-1', '0x10000', 'bogus', '18446744073709551615'):
            with self.subTest(sectors=sectors):
                (self.linux.block / 'sda2/size').write_text(sectors + '\n')
                self.linux.init()
                self.assertFalse((self.root / 'run/log.bin').exists())
                with self.assertRaises(SystemExit):
                    self.fetch('unixnu')
                self.assertTrue(self.shell.closed)
                self.assertEqual(self.shell.pulled, [])
                self.assertEqual(self.linux.reads(), [])

    def test_exact_minimum_capacity(self):
        path = self.linux.partition('sda1', 'userdata', sectors=65536)
        path.write_bytes(log_window('userdata'))
        self.assertIn('root-partition=userdata', self.linux.init().stdout)
        self.assertEqual(self.fetch().name, 'userdata-1234')

    def test_failed_and_short_reads(self):
        path = self.linux.partition('sda1', 'userdata')
        self.assertIn('read failed or short', self.linux.init(fail_dd=True).stdout)
        self.assertFalse((self.root / 'run/log.bin').exists())
        with path.open('r+b') as stream:
            stream.truncate(17 * reader.BLOCK)
        self.assertIn('read failed or short', self.linux.init().stdout)
        self.assertFalse((self.root / 'run/log.bin').exists())
        with self.assertRaises(SystemExit):
            self.fetch()
        self.assertEqual(self.shell.pulled, [])

    def test_cli_matches_running_cmdline_before_reads(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu')
        (self.root / 'run/log.bin').write_bytes(log_window('userdata'))
        for cmdline, name in [('ufs-root-partition=unixnu', 'userdata'), ('console=tty0', 'unixnu'),
                              ('ufs-root-partition=', 'unixnu')]:
            with self.subTest(cmdline=cmdline, name=name):
                self.linux.cmdline(cmdline)
                with self.assertRaises(SystemExit):
                    self.fetch(name)
                self.assertTrue(self.shell.closed)
                self.assertEqual(self.shell.pulled, [])
                self.assertEqual(self.linux.reads(), [])

    def test_fetch_unixnu_log_export_and_diag_read_only(self):
        userdata = self.linux.partition('sda1', 'userdata', export=True)
        unixnu = self.linux.partition('sda2', 'unixnu', export=True)
        before = {p: hashlib.sha256(p.read_bytes()).digest() for p in (userdata, unixnu)}
        self.linux.cmdline('ufs-root-partition=unixnu')
        (self.root / 'run/log.bin').write_bytes(log_window('userdata'))  # stale, unsafe cached window
        run = self.fetch('unixnu')
        self.assertEqual((run / 'msgbuf.txt').read_bytes(), b'unixnu\n')
        self.assertEqual((run / 'export/files/from.txt').read_text(), 'unixnu')
        self.assertEqual((run / 'diag/files/from.txt').read_text(), 'unixnu-diag')
        self.assertEqual(len(self.linux.reads()), 3)
        for command in self.linux.reads():
            self.assertIn('/dev/sda2 ', command)
            self.assertIn('of=' + str(self.root / 'run') + '/', command)
            self.assertNotIn('/dev/sda1 ', command)
        self.assertEqual(before, {p: hashlib.sha256(p.read_bytes()).digest() for p in (userdata, unixnu)})
        self.assertEqual(self.shell.sent, [])

    def test_fetch_userdata_compatibility(self):
        self.linux.partition('sda1', 'userdata')
        self.linux.partition('sda2', 'unixnu')
        run = self.fetch()
        self.assertEqual((run / 'msgbuf.txt').read_bytes(), b'userdata\n')
        self.assertIn('/dev/sda1 ', self.linux.reads()[0])

    def test_export_bounds_refused(self):
        self.linux.partition('sda1', 'unixnu', window=log_window('unixnu', first=7, export_bytes=reader.BLOCK + 1))
        self.linux.cmdline('ufs-root-partition=unixnu')
        with self.assertRaisesRegex(SystemExit, 'outside the reserved export region'):
            self.fetch('unixnu')
        self.assertTrue(self.shell.closed)
        self.assertEqual(len(self.linux.reads()), 1)  # log only, no overflowing export read
        self.assertEqual(self.shell.pulled, ['/run/log.bin'])

    def test_export_capacity_refused(self):
        self.linux.partition('sda1', 'unixnu', window=log_window('unixnu', export=True), sectors=(reader.LOG_BLOCKS + 4) * 8)
        self.linux.cmdline('ufs-root-partition=unixnu')
        # Test the exact generated extent gate without relying on a mismatched fake log offset.
        command = reader.partition_read_command('unixnu', 'export', reader.LOG_BLOCKS + 8, 1)
        self.assertIn('partition too small', self.linux.execute(command).stdout)
        self.assertEqual(self.linux.reads(), [])

    def test_argparse_forwards_root_partition(self):
        with patch.object(sys, 'argv', ['read-sheng-log.py', '--port', 'fake', '--root-partition', 'unixnu', '--no-reboot']), \
             patch.object(reader, 'fetch') as fetch:
            reader.main()
            self.assertEqual(fetch.call_args.kwargs['root_partition'], 'unixnu')
        for name in ('', '123', '../userdata', 'a' * 32, 'ünixnu'):
            result = subprocess.run([sys.executable, '-I', str(ROOT / 'scripts/read-sheng-log.py'), '--root-partition', name],
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
            self.assertEqual(result.returncode, 2)
            self.assertIn(b'root partition must be', result.stderr)

    def test_existing_builder_append_sets_reader_cmdline(self):
        # Synthetic header and inert bytes test the existing config generator, not a bootable Linux image.
        header = bytearray(2048)
        header[:8] = b'ANDROID!'
        struct.pack_into('<10I', header, 8, 4, 0x80000000, 0, 0, 0, 0, 0, 2048, 0, 0)
        boot, stub, out = self.root / 'fake-boot', self.root / 'inert-input', self.root / 'fake-reader'
        boot.write_bytes(bytes(header) + b'FAKE')
        stub.write_bytes(b'NOT EXECUTABLE')
        result = subprocess.run([sys.executable, '-I', str(ROOT / 'package/linux-log/build-linux-log-boot.py'),
                                 '--boot', str(boot), '--busybox', str(stub), '--rebootbl', str(stub), '--out', str(out),
                                 '--append', 'ufs-root-partition=unixnu'],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        cmdline = out.read_bytes()[64:576].split(b'\0', 1)[0].decode()
        self.assertEqual(reader.root_partition_from_cmdline(cmdline), 'unixnu')
        self.assertEqual(cmdline.count('ufs-root-partition=unixnu'), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
