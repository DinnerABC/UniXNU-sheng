#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile and run pure-kernel Focus Pen codecs, HID contracts, and battery queue tests."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out', required=True, type=Path)
    args = p.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    results = []
    common = ['xcrun', '--sdk', 'macosx', 'clang', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
              '-fsanitize=address,undefined', '-fno-omit-frame-pointer']

    kernel_tests = [
        ('power', ROOT / 'package/tests/pen_power_host.c', ['-std=c11']),
        ('pressure-cache', ROOT / 'package/tests/pen_pressure_cache.cpp', ['-std=c++20']),
        ('stroke-motion', ROOT / 'package/tests/sheng_pen_host.cpp', ['-std=c++20']),
    ]
    for name, source, extra in kernel_tests:
        exe = out / (name + '-host')
        command = common + extra + [str(source), '-o', str(exe)]
        subprocess.run(command, check=True)
        run = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
        print(run.stdout, end='')
        results.append(dict(name=name, command=command, stdout=run.stdout, stderr=run.stderr, exit_code=run.returncode))

    # Exercise the actual production methods in package/ShengBattery.cpp.
    source = (ROOT / 'package/ShengBattery.cpp').read_text()
    methods = []
    for marker in ('    void pump() {', '    static void penAction(', '    static void requestAction('):
        start = source.index(marker)
        end = source.index('{', start) + 1
        depth = 1
        while depth:
            if source[end] == '{':
                depth += 1
            elif source[end] == '}':
                depth -= 1
            end += 1
        methods.append(source[start:end])
    wrapper = (ROOT / 'package/tests/pen_battery_queue_host.cpp.in').read_text().replace('@METHODS@', '\n'.join(methods))
    cpp = out / 'queue.cpp'
    cpp.write_text(wrapper)
    objects = []
    for stem in ('ShengBattmgr', 'ShengChargeAuth'):
        obj = out / (stem + '.o')
        subprocess.run(common + ['-std=c11', '-c', str(ROOT / 'package' / (stem + '.c')), '-o', str(obj)], check=True)
        objects.append(str(obj))
    exe = out / 'queue-host'
    subprocess.run(common + ['-std=c++20', '-DXNU_TARGET_OS_OSX=1', '-I', str(ROOT / 'package'), str(cpp), *objects, '-o', str(exe)], check=True)
    run = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
    print(run.stdout, end='')
    results.append(dict(name='production-queue', stdout=run.stdout, stderr=run.stderr, exit_code=run.returncode))

    for name, script in (
        ('hid-contract', ROOT / 'scripts/check-focus-pen-host.py'),
        ('hid-ble-pen', ROOT / 'drivers/ShengHidInput/test_pen_ble.py'),
    ):
        run = subprocess.run([sys.executable, '-I', str(script)], check=True, capture_output=True, text=True)
        print(run.stdout, end='')
        results.append(dict(name=name, stdout=run.stdout, exit_code=run.returncode))

    (out / 'results.json').write_text(json.dumps(dict(results=results, userspace_daemon=False), indent=2) + '\n')


if __name__ == '__main__':
    main()
