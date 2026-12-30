#!/usr/bin/env python3
"""Build the optional Windows or Linux x64 NGX module with the NVIDIA DLSS 310.9.16 SDK."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path, help='NVIDIA/DLSS v310.9.16 directory with Git LFS binaries')
    parser.add_argument('output', type=Path, help='NGEGL Vulkan output directory')
    args = parser.parse_args()
    system = platform.system()
    if system not in ('Windows', 'Linux') or platform.machine().lower() not in ('amd64', 'x86_64'):
        parser.error('NGX requires a native Windows or Linux x64 build')
    root = Path(__file__).resolve().parents[1]
    src = root / 'src/libANGLE/renderer/vulkan'
    lib = args.sdk.resolve() / 'lib' / (system + '_x86_64')
    files = {
        lib / 'x64/nvsdk_ngx_s.lib': '7b9a5239c1145af5f645ab472aa066f9ea79db36ac819562312aae69d65f3765',
        lib / 'rel/nvngx_dlss.dll': 'd00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e',
        lib / 'rel/nvngx_dlssd.dll': 'b49435ae346f227feafe7bbe937d88277ea0ee7323975ec06488f377fdb46cee',
    } if system == 'Windows' else {
        lib / 'libnvsdk_ngx.a': 'd3c50bb0d9624fc35e502a8e929b8fc1e2b505017ebdb84c0d5b627e11a235df',
        lib / 'rel/libnvidia-ngx-dlss.so.310.9.16': '30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6',
        lib / 'rel/libnvidia-ngx-dlssd.so.310.9.16': 'a5d59de18841f15779039dda567a15dd723ba737915f489271fdb5f109fbfb96',
    }
    for path, digest in files.items():
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            parser.error(f'Expected the v310.9.16 {system} release binary at {path}. Check Git LFS.')
    args.output.mkdir(parents=True, exist_ok=True)
    headers = args.sdk.resolve() / 'include'
    vulkan = root / 'third_party/vulkan-headers/src/include'
    if system == 'Windows':
        with tempfile.TemporaryDirectory() as work:
            subprocess.run(['cl.exe', '/nologo', '/std:c++17', '/EHsc', '/O2', '/LD', '/MT',
                            '/I', headers, '/I', vulkan, src / 'NgeDlss.cpp',
                            lib / 'x64/nvsdk_ngx_s.lib', 'advapi32.lib', 'user32.lib', 'shell32.lib',
                            'ole32.lib', 'wintrust.lib', 'crypt32.lib', 'shlwapi.lib',
                            '/link', '/MACHINE:X64', '/EXPORT:ngeDlssV1', '/OUT:libnge_dlss.dll'],
                           cwd=work, check=True)
            shutil.copyfile(Path(work) / 'libnge_dlss.dll', args.output / 'libnge_dlss.dll')
    else:
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-shared', '-fPIC',
                        '-fvisibility=hidden', '-I', headers, '-I', vulkan,
                        src / 'NgeDlss.cpp', lib / 'libnvsdk_ngx.a', '-ldl', '-pthread',
                        '-Wl,--exclude-libs,ALL,-z,defs', '-o', args.output / 'libnge_dlss.so'], check=True)
    for path in files:
        if path.parent.name == 'rel':
            shutil.copyfile(path, args.output / path.name)
    shutil.copyfile(args.sdk / 'LICENSE.txt', args.output / 'NVIDIA-DLSS-LICENSE.txt')


if __name__ == '__main__':
    main()
