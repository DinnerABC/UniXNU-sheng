#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build and stage the NativeANE cold-path runtime (native-aned, native-ane-compiler,
Hexagon v73 libqcom_htp_skel.so, and org.unixnu.native-aned.plist LaunchDaemon) into
the macOS Data addon so ANE/CDSP offload starts automatically at boot."""
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ANE_DIR = ROOT / 'package' / 'NativeANE'


def run(cmd, env=None):
    subprocess.run(cmd, check=True, env=env)


def main():
    if len(sys.argv) != 2:
        raise SystemExit(f'usage: {sys.argv[0]} <stage_dir>')
    stage = Path(sys.argv[1]).resolve()
    bin_dir = stage / 'bin'
    daemons_dir = stage / 'daemons'
    work_dir = stage / '_work'
    bin_dir.mkdir(parents=True, exist_ok=True)
    daemons_dir.mkdir(parents=True, exist_ok=True)
    work_dir.mkdir(parents=True, exist_ok=True)

    # 1. Build arm64e native-aned (4 KiB page codesigned)
    aned_bin = bin_dir / 'native-aned'
    env = os.environ.copy()
    env.setdefault('DEVELOPER_DIR', '/Applications/Xcode.app/Contents/Developer')
    run([
        'xcrun', 'clang++', '-arch', 'arm64e', '-std=c++17', '-O2', '-fobjc-arc',
        '-Wall', '-Wextra',
        str(ANE_DIR / 'daemon' / 'native_aned.mm'),
        '-framework', 'Foundation', '-framework', 'IOKit',
        '-o', str(aned_bin),
    ], env=env)
    run(['codesign', '--force', '--sign', '-', '--pagesize', '4096', str(aned_bin)])
    run(['codesign', '--verify', '--strict', str(aned_bin)])
    aned_bin.chmod(0o755)

    # 2. Build freestanding Hexagon v73 Method-1 DSP skel (libqcom_htp_skel.so)
    skel_out = work_dir / 'htp-v73'
    run(['/bin/sh', str(ANE_DIR / 'dsp' / 'hexagon' / 'build-v73.sh'), str(skel_out)], env=env)
    skel_dst = bin_dir / 'libqcom_htp_skel.so'
    shutil.copy2(skel_out / 'libqcom_htp_skel.so', skel_dst)
    skel_dst.chmod(0o644)

    # 3. Stage offline MIL compiler
    comp_dst = bin_dir / 'native-ane-compiler'
    shutil.copy2(ANE_DIR / 'compiler' / 'native-ane-compiler', comp_dst)
    comp_dst.chmod(0o755)

    # 4. Stage boot-time LaunchDaemon plist
    plist_dst = daemons_dir / 'org.unixnu.native-aned.plist'
    shutil.copy2(ANE_DIR / 'daemon' / 'org.unixnu.native-aned.plist', plist_dst)
    plist_dst.chmod(0o644)

    shutil.rmtree(work_dir, ignore_errors=True)
    report = {
        'staged': True,
        'directories': {
            'bin': 'bin',
            'Library/LaunchDaemons': 'daemons',
        },
        'files': [
            'bin/native-aned',
            'bin/native-ane-compiler',
            'bin/libqcom_htp_skel.so',
            'Library/LaunchDaemons/org.unixnu.native-aned.plist',
        ],
    }
    (stage / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Staged NativeANE runtime (native-aned + v73 skel + compiler + LaunchDaemon)')


if __name__ == '__main__':
    main()
