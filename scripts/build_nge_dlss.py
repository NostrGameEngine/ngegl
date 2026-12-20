#!/usr/bin/env python3
"""Build the optional Linux x86-64 NGX module using the NVIDIA DLSS 310.9.16 SDK."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path, help='NVIDIA/DLSS v310.9.16 directory with Git LFS binaries')
    parser.add_argument('output', type=Path, help='Directory containing libGLESv2.so')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    src = root / 'src/libANGLE/renderer/vulkan'
    lib = args.sdk / 'lib/Linux_x86_64'
    files = {
        lib / 'libnvsdk_ngx.a': 'd3c50bb0d9624fc35e502a8e929b8fc1e2b505017ebdb84c0d5b627e11a235df',
        lib / 'rel/libnvidia-ngx-dlss.so.310.9.16': '30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6',
        lib / 'rel/libnvidia-ngx-dlssd.so.310.9.16': 'a5d59de18841f15779039dda567a15dd723ba737915f489271fdb5f109fbfb96',
    }
    for path, digest in files.items():
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            parser.error(f'Expected the v310.9.16 Linux release binary at {path}. Check Git LFS.')
    args.output.mkdir(parents=True, exist_ok=True)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', '-shared', '-fPIC',
                    '-fvisibility=hidden', '-I', args.sdk / 'include',
                    '-I', root / 'third_party/vulkan-headers/src/include',
                    src / 'NgeDlss.cpp', lib / 'libnvsdk_ngx.a', '-ldl', '-pthread',
                    '-Wl,--exclude-libs,ALL,-z,defs', '-o', args.output / 'libnge_dlss.so'], check=True)
    for path in files:
        if path.parent.name == 'rel':
            shutil.copyfile(path, args.output / path.name)
    shutil.copyfile(args.sdk / 'LICENSE.txt', args.output / 'NVIDIA-DLSS-LICENSE.txt')


if __name__ == '__main__':
    main()
