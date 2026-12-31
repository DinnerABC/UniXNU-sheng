# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage the sheng 26C5035r optional GOP interfaces in the device build directory."""
import hashlib
from pathlib import Path
import subprocess
import tempfile

# Public GopFramebuffer f9a4a047. Re-review both sides when changing the pin.
INPUTS = {
    'NativeDpuBackend.h': 'c21c6e8642d2a8e20922363d818cc26f1e69acc84a5462383347d44b1d0abee8',
    'NativeLegacyDisplay.cpp': '7e70473cff8d021555b5f6e9072cab2e40f60cfb84fb95f8705fbd635f82f1ad',
}
OUTPUTS = {
    'NativeDpuBackend.h': 'b3aca771a29d7b314e35252cd18886cea7599eb58f38a3ed22f2ffc8520da221',
    'NativeLegacyDisplay.cpp': 'f0b11e5295374398bf7cf9032283b4cc978a767ffbfa8a7bf8ea574819045863',
}
INCLUDES = ('ShengDpu9Motion.h', 'ShengDpu9Layers.inc', 'ShengDpu9Video.inc', 'ShengDpu9Planes.inc')


def stage_frontend(gop: Path, display: Path, dest: Path) -> None:
    """Use private copies so parallel builds and the shared driver remain independent."""
    source, board = gop.resolve(strict=True), display.resolve(strict=True)
    target = dest.resolve()
    if dest.is_symlink() or target.is_relative_to(source) or target.is_relative_to(board):
        raise ValueError('Expected a build directory separate from the display sources')
    target.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target, prefix='prepare-') as scratch:
        work = Path(scratch)
        for name, expected in INPUTS.items():
            data = (source / name).read_bytes()
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError(f'{name} differs from GopFramebuffer f9a4a047. Check the sheng feed pin.')
            (work / name).write_bytes(data)
        subprocess.run(['patch', '-f', '-s', '-F', '0', '-p1', '-i', board / 'GopFramebuffer.patch'],
                       cwd=work, check=True, timeout=30)
        for name, expected in OUTPUTS.items():
            if hashlib.sha256((work / name).read_bytes()).hexdigest() != expected:
                raise ValueError(f'Unexpected sheng display patch result for {name}')
        for name in INCLUDES:
            (work / name).write_bytes((board / name).read_bytes())
        for name in (*OUTPUTS, *INCLUDES):
            (work / name).replace(target / name)
