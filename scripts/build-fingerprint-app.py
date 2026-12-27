#!/usr/bin/env python3
"""UniXNU macOS fingerprint runtime builder. The client is maintained separately."""
import os
from pathlib import Path
import subprocess
import sys

device = Path(__file__).resolve().parents[1]
source = Path(os.environ.get('SHENG_FINGERPRINT_SOURCE', device.parent / 'xiaomi-fingerprint-macos')).resolve()
builder = source / 'scripts/build.py'
if len(sys.argv) != 2 or not builder.is_file():
    raise SystemExit('Select the fingerprint source checkout with SHENG_FINGERPRINT_SOURCE')
if (device / 'package/FingerprintABI.h').read_bytes() != (source / 'include/FingerprintABI.h').read_bytes():
    raise SystemExit('Fingerprint ABI mismatch between device and user space')
subprocess.run([sys.executable, str(builder), '--system-addon', '--out', sys.argv[1]], check=True)
