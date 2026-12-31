#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package an existing UCRT64 build with the independently built LGPL FFmpeg."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess


def run(args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2])
    ap.add_argument('--build', type=Path, required=True)
    ap.add_argument('--ffmpeg-prefix', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True, help='New, unused package directory')
    ap.add_argument('--compiler-bin', type=Path, default=Path(shutil.which('gcc') or 'gcc').resolve().parent)
    ap.add_argument('--ffmpeg-sources', type=Path, required=True, help='Folder with the verified official source archive/signature')
    args = ap.parse_args()
    root, build, prefix, out, compiler, sources = [p.resolve() for p in
        (args.root, args.build, args.ffmpeg_prefix, args.output, args.compiler_bin, args.ffmpeg_sources)]
    assert os.name == 'nt', 'Run with the Windows MSYS2 UCRT64 Python interpreter.'
    if out.exists():
        ap.error('Output already exists; choose a new output folder. Existing packages are never deleted.')
    for p in (build / 'dect2.exe', build / 'dect2cli.exe', prefix / '.harogic-ffmpeg-build', sources / 'ffmpeg-9.1.tar.xz'):
        if not p.is_file():
            ap.error(f'Missing {p}')
    objdump, strip = compiler / 'objdump.exe', compiler / 'strip.exe'
    bash = compiler.parent.parent / 'usr/bin/bash.exe'
    for p in (objdump, strip, bash):
        if not p.is_file():
            ap.error(f'Missing tool: {p}')
    out.mkdir(parents=True)
    logs = out.parent / (out.name + '-checks')
    logs.mkdir()
    origin = {}

    def copy(src, dest=None):
        dst = out / (dest or src.name)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        origin[dst.relative_to(out).as_posix()] = str(src)
        return dst

    for old, new in [('dect2.exe', 'OnAir.exe'), ('dect2cli.exe', 'onair-cli.exe')]:
        copy(build / old, new)
    for name in ('htra_api.dll', 'libliquid.dll', 'vcomp140.dll'):
        copy(root / 'htraapi/lib/windows-x64' / name)
    copy(build / 'libcodec2.dll')
    ff = sorted((prefix / 'bin').glob('*.dll'))
    assert ff, 'No FFmpeg shared libraries'
    for p in ff:
        copy(p)

    # Resolve transitively from a clean directory, preferring the selected
    # FFmpeg prefix. Never let system MSYS2 FFmpeg overwrite the LGPL DLLs.
    done = set()
    queue = list(out.glob('*.exe')) + list(out.glob('*.dll'))
    while queue:
        path = queue.pop(0)
        if path.name.lower() in done:
            continue
        done.add(path.name.lower())
        text = subprocess.check_output([str(objdump), '-p', str(path)], text=True, errors='replace')
        for name in re.findall(r'DLL Name:\s*(\S+)', text):
            if (out / name).is_file():
                queue.append(out / name)
                continue
            if name.lower().startswith(('api-ms-', 'ext-ms-')):
                continue
            if (Path(os.environ['SYSTEMROOT']) / 'System32' / name).is_file():
                continue
            if re.match(r'^(av(codec|format|util|device|filter)|sw(scale|resample))-\d+\.dll$', name, re.I):
                raise RuntimeError(f'{path.name}: {name} is missing from the selected FFmpeg prefix')
            src = next((folder / name for folder in (prefix / 'bin', compiler) if (folder / name).is_file()), None)
            if src is None:
                raise RuntimeError(f'{path.name}: unresolved runtime {name}')
            queue.append(copy(src))

    for p in list(out.glob('*.exe')) + list(out.glob('*.dll')):
        if p.name.lower() not in {'htra_api.dll', 'libliquid.dll', 'vcomp140.dll'}:
            run([strip, '--strip-unneeded', p])
    (out / 'RUNTIME-SHA256SUMS.txt').write_text(''.join(
        f'{sha(p)}  {p.name}\n' for p in sorted(out.iterdir()) if p.suffix.lower() in {'.exe', '.dll'}), encoding='ascii')
    (logs / 'runtime-origins.json').write_text(json.dumps(origin, indent=2), encoding='utf-8')
    env = os.environ.copy()
    env['PATH'] = str(compiler) + os.pathsep + str(bash.parent) + os.pathsep + env.get('PATH', '')
    for script in ('check_win_dlls.sh', 'check_lgpl_bundle.sh'):
        command = [bash, (root / 'tools/package' / script).as_posix()]
        command += [out.as_posix()] if script == 'check_win_dlls.sh' else [(out / 'OnAir.exe').as_posix(), out.as_posix()]
        with (logs / (script + '.log')).open('w', encoding='utf-8') as log:
            run(command, env=env, stdout=log, stderr=subprocess.STDOUT)

    for name in ('LICENSE', 'ADDITIONAL-TERMS.md', 'CONTRIBUTORS.md', 'THIRD_PARTY.md', 'NOTICE.md'):
        copy(root / name)
    copy(root / 'packaging/windows/HAROGIC-NOTICES.md', 'LICENSE-NOTICES-BINARIES.md')
    if (root / 'VALIDATION-HAROGIC.md').is_file():
        copy(root / 'VALIDATION-HAROGIC.md')
    shutil.copytree(root / 'LICENSES', out / 'LICENSES')
    for folder in ('gcc', 'libgcc', 'libwinpthread', 'glfw'):
        p = compiler.parent / 'share/licenses' / folder
        if p.is_dir():
            shutil.copytree(p, out / 'licenses' / folder)
    (out / 'licenses/codec2').mkdir(parents=True)
    copy(root / 'third_party/codec2/COPYING', 'licenses/codec2/COPYING')
    copy(root / 'third_party/codec2/README-OnAir.md', 'licenses/codec2/NOTICE.md')
    copy(root / 'packaging/licenses/liquid-dsp/COPYING', 'licenses/liquid-dsp/COPYING')
    shutil.copytree(prefix / 'licenses/ffmpeg', out / 'licenses/ffmpeg')
    for name in ('ffmpeg-9.1.tar.xz', 'ffmpeg-9.1.tar.xz.asc', 'ffmpeg-devel.asc'):
        copy(sources / name, 'source/ffmpeg/' + name)
    copy(root / 'tools/package/build_ffmpeg_windows_harogic.sh', 'source/ffmpeg/build_ffmpeg_windows_harogic.sh')
    (out / 'CalFile').mkdir()
    (out / 'CalFile/README.txt').write_text('Place the calibration files supplied for your own instrument here. No per-device calibration files are distributed.\n', encoding='ascii')
    (out / 'Start-OnAir-HAROGIC.cmd').write_text('@echo off\r\ncd /d "%~dp0"\r\nset "ONAIR_NO_UPDATE_CHECK=1"\r\nstart "" "%~dp0OnAir.exe"\r\n', encoding='ascii', newline='')
    (out / 'README.txt').write_text('''OnAir SDR - HAROGIC Edition (Windows 10/11 x64 preview)

Extract the entire folder to a writable local directory, then run
Start-OnAir-HAROGIC.cmd (or OnAir.exe). Keep the DLLs next to the EXE.
No MSYS2, compiler or FFmpeg installation is required to run this package.
Optional speech models and extra plug-ins are not preinstalled.
Install the HAROGIC device driver before using USB and provide the calibration
files supplied for your instrument in CalFile. ETH uses the instrument IP and
port (default 5000). Device_Open results 0 and -49 remain accepted; matching
firmware/API versions are recommended. The HTRA API runtime is version 0.55.100.

This is a PREVIEW with known sample drops in Remote ID, Analog TV, Auracast,
MUSE and GeoNetCast. See VALIDATION-HAROGIC.md. Do not treat it as a zero-drop
or fully verified RF decoder release. ETH throughput and clean-machine tests
were not performed in the 16-mode USB validation round.

Get HAROGIC updates/source from https://github.com/HAROGIC-Technologies/OnAir-SDR
Do not use the original upstream updater to overwrite this fork. The CMD
launcher disables its startup update check; leave automatic updates disabled.

Based on OnAir by Kristijonas Adomaitis - https://on-air.dev
OnAir contributors: https://github.com/adswill/OnAir-SDR/blob/main/CONTRIBUTORS.md
Licence and attribution files accompany the program.
''', encoding='ascii')
    print(json.dumps({'package': str(out), 'checks': str(logs), 'runtime_files': len(done), 'status': 'staged_and_checks_passed'}), flush=True)
    print('Run the packaged USB/media/GUI smoke checks before archiving.', flush=True)


if __name__ == '__main__':
    main()
