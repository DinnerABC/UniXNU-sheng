#!/usr/bin/env python3
"""Fetch the UniXNU diagnostic log (package/BootLog.c) from the sheng log reader (package/linux-log) over its USB CDC ACM shell and
decode it; then, unless --no-reboot, run /bin/rebootbl so the tablet returns to fastboot.

usage: read-sheng-log.py [--port /dev/cu.usbmodemXXXX] [--out build/sheng-logs] [--no-reboot] [--wait 120] [--root-partition userdata]
       read-sheng-log.py --decode log.bin [--out DIR]       (decode a saved window only)
       read-sheng-log.py --prev prev.bin [--out DIR]        (decode the previous run's copy: sysctl -b kern.unixnu_prev_log)
Output: DIR/<tag>-<boot id>/ log.bin, header.txt, msgbuf.txt, slots.txt (every slot of the run, oldest first) and latest.txt; with a
header that names an export, also export.bin and export/ (the render server's pipeline-cache directory, files plus manifest.json). A version
3 export lies in the region below the log window and is fetched from the reader on its own; --decode reports it but cannot unpack it."""
import argparse
import base64
import glob
import gzip
import hashlib
import json
import os
import re
import select
import shlex
import struct
import sys
import termios
import time
import tty
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BLOCK = 4096
HEADER = struct.Struct('<8sIIQQ8I6I32s')
FIELDS = ('magic', 'version', 'header_bytes', 'boot_id', 'first_lba', 'window_blocks', 'msg_first', 'msg_blocks', 'msg_bytes',
          'slot_first', 'slot_blocks', 'slot_count', 'slots_written', 'uptime_s', 'rounds', 'write_errors', 'gpt_open', 'gpt_last',
          'state', 'tag')
EXPORT = struct.Struct('<4I')   # version 2: export_first, export_blocks, export_bytes, export_generation
EXPORT_FIELDS = ('export_first', 'export_blocks', 'export_bytes', 'export_generation')
EXPORT3 = struct.Struct('<I')   # version 3: export_below (the export region ends that many blocks below the window)
DIAG4 = struct.Struct('<II')    # version 4: diag_first, diag_bytes (package/BootDiagExport.c, in the same region)
MSG5 = struct.Struct('<4I')     # version 5: msg_mode (0 linear, 1 stream ring), msg_resyncs, msg_head_lo, msg_head_hi
LOG_BLOCKS = 8192               # the window the reader dumps (package/linux-log/init, NativeUfs kLogReserveBlocks)
ROOT_PARTITION_ARG = 'ufs-root-partition'


def root_partition_name(value):
    """Same ASCII, letter-first GPT name contract as the native UFS boot argument."""
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_-]{0,30}', value, re.ASCII):
        raise argparse.ArgumentTypeError('root partition must be 1–31 ASCII letters, digits, underscores or hyphens, starting with a letter')
    return value


def root_partition_from_cmdline(cmdline):
    values = [arg for arg in cmdline.split() if arg == ROOT_PARTITION_ARG or arg.startswith(ROOT_PARTITION_ARG + '=')]
    if len(values) > 1:
        raise SystemExit('reader cmdline: duplicate ' + ROOT_PARTITION_ARG)
    if not values:
        return 'userdata'
    if values[0] == ROOT_PARTITION_ARG:
        raise SystemExit('reader cmdline: ' + ROOT_PARTITION_ARG + ' requires a value')
    try:
        return root_partition_name(values[0].split('=', 1)[1])
    except argparse.ArgumentTypeError as error:
        raise SystemExit('reader cmdline: ' + str(error)) from error


def partition_read_command(root_partition, name, blocks_from_end, blocks):
    """Read one bounded extent from exactly one PARTNAME to RAM; emit a success marker only after a complete dd."""
    root_partition_name(root_partition)
    if name not in ('log', 'export', 'diag') or not 0 < blocks <= blocks_from_end <= (1 << 63) - 1:
        raise SystemExit('invalid reader extent')
    # This runs on the Linux serial shell, not on the host. No source partition is mounted or opened for writing.
    return f'''read_region() {{
    P=; N=0;
    for u in /sys/class/block/*/uevent; do
        [ -f "$u" ] || continue;
        if grep -F -x -q 'PARTNAME={root_partition}' "$u"; then
            P=$(basename "$(dirname "$u")"); N=$((N + 1));
        fi;
    done;
    [ "$N" -eq 1 ] || {{ echo 'ROOT_ERROR missing or duplicate PARTNAME={root_partition}'; return 1; }};
    S=$(cat "/sys/class/block/$P/size") || {{ echo 'ROOT_ERROR cannot read size'; return 1; }};
    case "$S" in ''|*[!0-9]*) echo 'ROOT_ERROR invalid size'; return 1;; esac;
    [ "$S" -le 9223372036854775807 ] 2>/dev/null || {{ echo 'ROOT_ERROR size overflow'; return 1; }};
    [ "$((S % 8))" -eq 0 ] || {{ echo 'ROOT_ERROR unaligned size'; return 1; }};
    B=$((S / 8));
    [ "$B" -ge {LOG_BLOCKS} ] && [ "$B" -ge {blocks_from_end} ] || {{ echo 'ROOT_ERROR partition too small'; return 1; }};
    dd if="/dev/$P" of=/run/{name}.bin bs={BLOCK} skip=$((B - {blocks_from_end})) count={blocks} 2>/dev/null ||
        {{ echo 'ROOT_ERROR read failed'; return 1; }};
    [ "$(wc -c < /run/{name}.bin)" -eq {blocks * BLOCK} ] || {{ echo 'ROOT_ERROR short read'; return 1; }};
    echo 'SHREAD_OK {blocks * BLOCK}';
}}; read_region'''.replace('\n', ' ')


def read_partition_region(run, root_partition, name, blocks_from_end, blocks):
    result = run(partition_read_command(root_partition, name, blocks_from_end, blocks), 300)
    if result.split() != [b'SHREAD_OK', str(blocks * BLOCK).encode()]:
        raise SystemExit(f'{name} region refused: {result!r}')


def unpack_export(blob, run, name='export'):
    """The export area's blob (package/BootLog.c, drivers/AdrenoMetal/CacheExport.h) into run/<name>/: the files and a manifest. The
    diagnostic export (name diag) has the same form with root /."""
    (run / f'{name}.bin').write_bytes(blob)
    raw_bytes, zbytes = struct.unpack_from('<II', blob, 8)
    if blob[:8] == b'SHEXP001':
        raw = zlib.decompress(blob[16:16 + zbytes])
    elif blob[:8] == b'SHEXR001':   # version 3: the stream as the plugin read it
        raw = blob[16:16 + raw_bytes]
    else:
        raise SystemExit('export holds no SHEXP001/SHEXR001 blob')
    if len(raw) != raw_bytes or raw[:8] != b'M2VCACH1':
        raise SystemExit('export blob is corrupt')
    at = 8
    (n,) = struct.unpack_from('<I', raw, at); at += 4
    root = raw[at:at + n].decode(); at += n
    (count,) = struct.unpack_from('<I', raw, at); at += 4
    out = run / name
    files = []
    for _ in range(count):
        plen, mode, uid, gid, size = struct.unpack_from('<IIIIQ', raw, at); at += 24
        rel = raw[at:at + plen].decode(); at += plen
        data = raw[at:at + size]; at += size
        if rel.startswith('/') or '..' in Path(rel).parts:
            raise SystemExit('export path escapes its directory: ' + rel)
        dest = out / 'files' / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        files.append(dict(path=rel, mode=mode, uid=uid, gid=gid, size=size, sha256=hashlib.sha256(data).hexdigest()))
    if at != len(raw):
        raise SystemExit('export blob has trailing bytes')
    (out / 'manifest.json').write_text(json.dumps(dict(directory=root, files=files, blob_sha256=hashlib.sha256(blob).hexdigest()), indent=1) + '\n')
    print(f'{out}: {count} files, {sum(f["size"] for f in files)} bytes from {root}')
    if (out / 'files/gpu.trace.bin').exists():
        import subprocess
        subprocess.run([sys.executable, str(Path(__file__).with_name('decode-gpu-trace.py')),
                        str(out / 'files'), '--out', str(out / 'gpu')], check=True)


    if (out/'files/kernel.latency.bin').exists():
        import subprocess
        command=[sys.executable,str(Path(__file__).with_name('decode-sheng-latency.py')),
                 str(out/'files/kernel.latency.bin'),'--out',str(out/'latency.jsonl')]
        for rel in ('private/var/tmp/NativeAdrenoMetal.trace/frames.trace',
                    'private/var/mobile/Library/Caches/com.apple.backboardd/m2v/frames.trace',
                    'private/var/root/Library/Caches/com.apple.backboardd/m2v/frames.trace'):
            frames=out/'files'/rel
            if frames.exists():command+=['--frames',str(frames)];break
        if (out/'files/kernel.touch.bin').exists():command+=['--touch',str(out/'files/kernel.touch.bin')]
        subprocess.run(command,check=True)



def header(blob):
    if len(blob) < BLOCK:
        raise SystemExit(f'log window too short ({len(blob)} bytes)')
    h = dict(zip(FIELDS, HEADER.unpack_from(blob)))
    if h['version'] >= 2:
        h.update(zip(EXPORT_FIELDS, EXPORT.unpack_from(blob, HEADER.size)))
    if h['version'] >= 3:
        (h['export_below'],) = EXPORT3.unpack_from(blob, HEADER.size + EXPORT.size)
    if h['version'] >= 4:
        h['diag_first'], h['diag_bytes'] = DIAG4.unpack_from(blob, HEADER.size + EXPORT.size + EXPORT3.size)
    if h['version'] >= 5:
        h['msg_mode'], h['msg_resyncs'], low, high = MSG5.unpack_from(blob, HEADER.size + EXPORT.size + EXPORT3.size + DIAG4.size)
        h['msg_head'] = low | high << 32
    return h


def messages(blob, h):
    """The kernel message buffer, oldest byte first. Version 5 in stream mode keeps a ring: the newest min(msg_head, area) bytes end
    at msg_head modulo the area. Every other header holds the linear form, msg_bytes long."""
    area = blob[h['msg_first'] * BLOCK:(h['msg_first'] + h['msg_blocks']) * BLOCK]
    if h.get('msg_mode') != 1:
        return area[:h['msg_bytes']]
    head, cap = h['msg_head'], len(area)
    if head <= cap:
        return area[:head]
    at = head % cap
    return area[at:] + area[:at]


PREV = struct.Struct('<8s4I')   # kern.unixnu_prev_log: magic, version, extent count, window blocks, reserved; then the extents


def prev_window(blob):
    """The window that kern.unixnu_prev_log (package/BootLog.c prev_log_copy) copied from: its extents back at their blocks, the rest
    zero, so that decode() reads it as the full window."""
    magic, version, extents, window_blocks, _ = PREV.unpack_from(blob, 0)
    if magic != b'SHPREV01' or version != 1:
        raise SystemExit(f'not a previous-run copy (magic {magic!r}, version {version})')
    table = struct.unpack_from(f'<{2 * extents}I', blob, PREV.size)
    window = bytearray(window_blocks * BLOCK)
    at = 4096
    for first, count in zip(table[0::2], table[1::2]):
        if first + count > window_blocks or at + count * BLOCK > len(blob):
            raise SystemExit('previous-run copy: an extent lies outside the window or the copy')
        window[first * BLOCK:(first + count) * BLOCK] = blob[at:at + count * BLOCK]
        at += count * BLOCK
    return bytes(window)


def decode(blob, out, expected_tag=None):
    h = header(blob)
    if h['magic'] != b'SHLOG001':
        raise SystemExit(f'no log header (magic {h["magic"]!r}): nothing was written, or the window is not the log')
    tag = h['tag'].split(b'\0')[0].decode(errors='replace') or 'untagged'
    run = out / f'{tag}-{h["boot_id"]:x}'
    run.mkdir(parents=True, exist_ok=True)
    (run / 'log.bin').write_bytes(blob)
    lines = []
    for key, value in h.items():
        if isinstance(value, bytes):
            value = value.split(b'\0')[0].decode(errors='replace')
        elif isinstance(value, str):
            value = value.split('\0')[0]
        lines.append(f'{key}={value}')
    (run / 'header.txt').write_text('\n'.join(lines) + '\n')
    records = []
    first_checkpoint = h['slot_first'] + h['slot_count'] * h['slot_blocks']
    for block in range(first_checkpoint, min(h['window_blocks'], len(blob) // BLOCK)):
        record = blob[block * BLOCK:(block + 1) * BLOCK].split(b'\0', 1)[0]
        if record.startswith(b'SHSTG001\n'):
            fields = dict(line.split('=', 1) for line in record.decode(errors='replace').splitlines() if '=' in line)
            if fields.get('tag') == (expected_tag or tag):
                records.append((int(fields.get('sequence', 0)), record))
    if records:
        records.sort(key=lambda item: item[0])
        (run / 'startup-checkpoints.txt').write_bytes(b'\n\n'.join(record for _, record in records) + b'\n')
        checkpoint = records[-1][1]
        (run / 'startup-checkpoint.txt').write_bytes(checkpoint + b'\n')
        print(checkpoint.decode(errors='replace'))
    msg = messages(blob, h)
    (run / 'msgbuf.txt').write_bytes(msg)
    count, written = h['slot_count'], h['slots_written']
    first = max(0, written - count)
    slots = []
    for n in range(first, written):
        at = (h['slot_first'] + (n % count) * h['slot_blocks']) * BLOCK
        slots.append(blob[at:at + h['slot_blocks'] * BLOCK].split(b'\0')[0].decode(errors='replace'))
    (run / 'slots.txt').write_text('\n'.join(slots))
    (run / 'latest.txt').write_text(slots[-1] if slots else '')
    if h.get('export_bytes') and not h.get('export_below'):
        start = h['export_first'] * BLOCK
        unpack_export(blob[start:start + h['export_bytes']], run)
    elif h.get('export_bytes'):
        print(f'export generation {h["export_generation"]}: {h["export_bytes"]} bytes below the window (fetched separately)')
    print(f'{run}: tag={tag} uptime={h["uptime_s"]}s slots={written} (kept {len(slots)}) rounds={h["rounds"]} '
          f'errors={h["write_errors"]} gpt={h["gpt_open"]:x}/{h["gpt_last"]:x} msgbuf={len(msg)} bytes')
    return run


class Port:
    def __init__(self, path, deadline=None):
        self.deadline = deadline
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[2] |= termios.CLOCAL | termios.CREAD
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def send(self, text):
        os.write(self.fd, text.encode())

    def read_until(self, marker, timeout):
        data, end = bytearray(), time.monotonic() + timeout
        if self.deadline is not None:
            end = min(end, self.deadline)
        while marker not in data:
            if time.monotonic() > end:
                raise SystemExit(f'timed out waiting for {marker!r}; last output: {bytes(data[-300:])!r}')
            ready, _, _ = select.select([self.fd], [], [], 0.5)
            if ready:
                chunk = os.read(self.fd, 1 << 16)
                if not chunk:
                    raise SystemExit('serial port closed')
                data += chunk
        return bytes(data)


def find_port(wait):
    end = time.time() + wait
    while time.time() < end:
        ports = sorted(glob.glob('/dev/cu.usbmodem*'))
        if ports:
            return ports[0]
        time.sleep(1)
    raise SystemExit('no /dev/cu.usbmodem* port: is the log reader booted?')


class Shell:
    def __init__(self, port_path, deadline=None):
        self.port = Port(port_path, deadline)
        try:
            time.sleep(0.5)
            self.port.send('\n')
            time.sleep(0.5)
            self.port.send('stty -echo 2>/dev/null; echo R$((40+2))R\n')
            self.port.read_until(b'R42R', 30)
        except BaseException:
            self.close()
            raise

    def close(self):
        self.port.close()

    # The markers are computed by the shell, so the echoed command (if echo is still on) never contains them. '@' is not a base64 character.
    def run(self, command, timeout=120):
        self.port.send('echo @@B$((40+2))@@; ' + command + '; echo @@E$((40+2))@@\n')
        data = self.port.read_until(b'@@E42@@', timeout)
        return data[data.rindex(b'@@B42@@') + 7:data.rindex(b'@@E42@@')].strip()

    # Transfer one gzip in 64 KiB pieces, each retried separately after checking its MD5.
    def pull(self, path, timeout=120, retries=6):
        path = shlex.quote(path)
        summary = self.run(f'gzip -c {path} > /run/l.gz; wc -c < /run/l.gz; md5sum /run/l.gz', timeout).split()
        total, want = int(summary[0]), summary[1].decode()
        piece, data = 65536, bytearray()
        for n in range((total + piece - 1) // piece):
            for attempt in range(retries):
                body = self.run(f'dd if=/run/l.gz bs={piece} skip={n} count=1 2>/dev/null | md5sum; dd if=/run/l.gz bs={piece} skip={n} count=1 2>/dev/null | base64', 60)
                first, _, rest = body.partition(b'\n')
                try:
                    chunk = base64.b64decode(re.sub(rb'[^A-Za-z0-9+/=]', b'', rest))
                except Exception:
                    chunk = b''
                if first.split() and hashlib.md5(chunk).hexdigest() == first.split()[0].decode():
                    break
                print(f'piece {n} corrupt; retrying', file=sys.stderr)
            else:
                raise SystemExit(f'piece {n} failed {retries} times')
            data += chunk
        if len(data) != total or hashlib.md5(data).hexdigest() != want:
            raise SystemExit('transfer does not match the reader\'s MD5')
        return bytes(data)


def fetch(port_path, out, reboot, retries=6, expected_tag=None, root_partition='userdata'):
    root_partition_name(root_partition)
    shell = Shell(port_path)
    run = shell.run
    def pull(path, timeout=120):
        return shell.pull(path, timeout, retries)

    try:
        cmdline, _, status = run('cat /proc/cmdline && echo SHCMDLINE_OK').rpartition(b'\n')
        if status != b'SHCMDLINE_OK':
            raise SystemExit('reader cmdline could not be read; refusing partition access')
        selected = root_partition_from_cmdline(cmdline.decode())
        if selected != root_partition:
            raise SystemExit(f'reader targets {selected!r}, not {root_partition!r}: build its cmdline with '
                             f'--append {ROOT_PARTITION_ARG}={root_partition}')
        # Read the exact target again rather than trusting an old init's cached userdata log.
        read_partition_region(run, root_partition, 'log', LOG_BLOCKS, LOG_BLOCKS)
        data = pull('/run/log.bin')
        (out / 'last-raw.gz').parent.mkdir(parents=True, exist_ok=True)
        (out / 'last-raw.gz').write_bytes(data)
        window = gzip.decompress(data)
        run_dir = decode(window, out, expected_tag)
        h = header(window)
        if expected_tag and h['tag'].split(b'\0', 1)[0].decode(errors='replace') != expected_tag:
            h['export_bytes'] = h['diag_bytes'] = 0

        # Exports must remain entirely below the log window, on the same selected partition.
        def region(first, size, name):
            blocks = (size + BLOCK - 1) // BLOCK
            below = h['export_below']
            if not 0 <= first < below or blocks <= 0 or first + blocks > below:
                raise SystemExit(f'{name} extent outside the reserved export region')
            read_partition_region(run, root_partition, name, LOG_BLOCKS + below - first, blocks)
            unpack_export(gzip.decompress(pull(f'/run/{name}.bin', 1800))[:size], run_dir, name)
            run(f'rm -f /run/{name}.bin /run/l.gz')

        # A region that fails to unpack still sends the tablet back to fastboot; the error is raised after.
        try:
            if h.get('export_bytes') and h.get('export_below'):
                region(h['export_first'], h['export_bytes'], 'export')
            if h.get('diag_bytes') and h.get('export_below'):
                region(h['diag_first'], h['diag_bytes'], 'diag')
        finally:
            if reboot:
                shell.port.send('/bin/rebootbl\n')
                print('sent rebootbl: the tablet should come back in fastboot')
        return run_dir
    finally:
        shell.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port')
    ap.add_argument('--out', type=Path, default=ROOT / 'build/sheng-logs')
    ap.add_argument('--no-reboot', action='store_true')
    ap.add_argument('--wait', type=int, default=120)
    ap.add_argument('--decode', type=Path)
    ap.add_argument('--prev', type=Path, help="kern.unixnu_prev_log output: the previous run's log, copied by the next run")
    ap.add_argument('--expected-tag')
    ap.add_argument('--root-partition', type=root_partition_name, default='userdata',
                    help='exact GPT PARTNAME; match Linux --append ufs-root-partition=NAME (default: userdata)')
    a = ap.parse_args()
    if a.decode:
        decode(a.decode.read_bytes(), a.out, a.expected_tag)
        return
    if a.prev:
        decode(prev_window(a.prev.read_bytes()), a.out, a.expected_tag)
        return
    fetch(a.port or find_port(a.wait), a.out, not a.no_reboot, expected_tag=a.expected_tag, root_partition=a.root_partition)


if __name__ == '__main__':
    main()
