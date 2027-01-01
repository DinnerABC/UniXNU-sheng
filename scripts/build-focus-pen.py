#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the sheng native Focus Pen addon layer; does not install or operate Bluetooth."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', required=True, type=Path, help='Empty destination for the addon layer')
    parser.add_argument('--target', choices=('arm64e-apple-macos27.0', 'arm64-apple-macos27.0'),
                        default='arm64e-apple-macos27.0', help='arm64 is for host checks only')
    args = parser.parse_args()
    out = args.out.resolve()
    if out.exists() and any(out.iterdir()):
        parser.error('output directory must be empty; never reuse a partially built addon')
    out.mkdir(parents=True, exist_ok=True)
    bin_dir = out / 'bin'
    app = out / 'Applications/Xiaomi Pen.app'
    resources = app / 'Contents/Resources'
    app_bin = app / 'Contents/MacOS'
    daemons, agents = out / 'Library/LaunchDaemons', out / 'Library/LaunchAgents'
    for directory in (bin_dir, resources, app_bin, daemons, agents):
        directory.mkdir(parents=True, exist_ok=True)
    common = ('xcrun', '--sdk', 'macosx', 'clang', '-target', args.target, '-O2', '-Wall', '-Wextra', '-Werror')
    pressure = bin_dir / 'unixnu-focus-pen'
    run(*common, '-std=c11', '-framework', 'IOKit', '-framework', 'CoreFoundation',
        ROOT / 'scripts/focus-pen.c', '-o', pressure)
    executable = app_bin / 'xiaomi-pen-status'
    run(*common, '-fobjc-arc', '-framework', 'AppKit', '-framework', 'CoreBluetooth', '-framework', 'IOKit',
        ROOT / 'scripts/pen/xiaomi-pen-status.m', '-o', executable)
    info = dict(CFBundleIdentifier='org.unixnu.xiaomi-pen-status', CFBundleName='Xiaomi Pen',
                CFBundleDisplayName='Xiaomi Pen', CFBundleExecutable='xiaomi-pen-status',
                CFBundlePackageType='APPL', CFBundleVersion='5', CFBundleShortVersionString='0.5',
                CFBundleIconFile='AppIcon', NSHighResolutionCapable=True,
                LSMinimumSystemVersion='27.0', LSUIElement=True,
                NSBluetoothAlwaysUsageDescription='连接磁吸位置检测到的小米焦点触控笔，接收笔压和按键。')
    (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(info))
    shutil.copy2(ROOT / 'scripts/pen/assets/AppIcon.icns', resources / 'AppIcon.icns')
    source_dir = resources / 'Source'
    source_dir.mkdir()
    (source_dir / 'scripts').mkdir()
    shutil.copytree(ROOT / 'scripts/pen', source_dir / 'scripts/pen',
                    ignore=shutil.ignore_patterns('__pycache__', '*.pyc'))
    for name in ('README.md', 'UPSTREAM.json'):
        shutil.copy2(ROOT / 'scripts/pen' / name, resources / name)
    shutil.copytree(ROOT / 'scripts/pen/licenses', resources / 'licenses')
    shutil.copy2(Path(__file__), source_dir / 'scripts' / Path(__file__).name)
    shutil.copy2(ROOT / 'scripts/focus-pen.c', source_dir / 'scripts/focus-pen.c')
    motion_header=ROOT / 'drivers/ShengHidInput/PenMotion.h'
    motion_source=source_dir / 'drivers/ShengHidInput'
    motion_source.mkdir(parents=True)
    shutil.copy2(motion_header,motion_source / motion_header.name)
    settings_header=motion_header.with_name("PenMotionSettings.h")
    shutil.copy2(settings_header,motion_source / settings_header.name)
    # Native clients require system Bluetooth permissions, qualified on the target separately.
    # No platform-application, task-port, keychain, HCI or sandbox-bypass entitlement.
    run('codesign', '--force', '--sign', '-', '--pagesize', '4096',
        '--identifier', 'org.unixnu.focus-pen', pressure)
    run('codesign', '--force', '--sign', '-', '--pagesize', '4096',
        '--entitlements', ROOT / 'scripts/pen/status.entitlements', app)
    for target in (pressure, app):
        run('codesign', '--verify', '--strict', target)
    daemon = dict(Label='org.unixnu.focus-pen', RunAtLoad=True, KeepAlive=True, ThrottleInterval=30,
                  ProgramArguments=['/private/var/ngpu/bin/unixnu-focus-pen'])
    agent = dict(Label='org.unixnu.xiaomi-pen-status', RunAtLoad=True, ThrottleInterval=30,
                 LimitLoadToSessionType='Aqua',
                 ProgramArguments=['/Applications/Xiaomi Pen.app/Contents/MacOS/xiaomi-pen-status', '--menu'])
    (daemons / 'org.unixnu.focus-pen.plist').write_bytes(plistlib.dumps(daemon))
    (agents / 'org.unixnu.xiaomi-pen-status.plist').write_bytes(plistlib.dumps(agent))
    sources = [ROOT / 'scripts/focus-pen.c', Path(__file__), motion_header, settings_header] + sorted((ROOT / 'scripts/pen').rglob('*'))
    sources = {str(path.relative_to(ROOT)): sha(path) for path in sources if path.is_file() and '__pycache__' not in path.parts}
    files = {str(path.relative_to(out)): sha(path) for path in sorted(out.rglob('*')) if path.is_file()}
    manifest = dict(version=1, target=args.target, source_sha256=sources, file_sha256=files,
                    runtime_identifiers=['org.unixnu.focus-pen', 'org.unixnu.xiaomi-pen-status'],
                    validation='compiled-and-signed-only; no device connection or pressure claim',
                    developer_dir=os.environ.get('DEVELOPER_DIR'),
                    sdk=subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip())
    (out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(json.dumps(dict(out=str(out), target=args.target, compiled=2, installed=False)))


if __name__ == '__main__':
    main()
