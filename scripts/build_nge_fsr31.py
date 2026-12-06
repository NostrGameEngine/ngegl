#!/usr/bin/env python3
# Copyright 2026 Nostr Game Engine contributors.
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Build the optional FidelityFX 3.1 Vulkan module for EGL_NGE_compositor."""

import argparse
from pathlib import Path
import subprocess


REPOSITORY = 'https://github.com/ychwch/FidelityFX-SDK-Linux.git'
REVISION = '2c90b7f4b877b97e5779aa4d09d338c1e29cb75c'


def run(*arguments, cwd=None):
    subprocess.run(arguments, cwd=cwd, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkout', type=Path, help='Dedicated FidelityFX source directory')
    parser.add_argument('build', type=Path, help='CMake build directory')
    parser.add_argument('cmake_arguments', nargs=argparse.REMAINDER)
    options = parser.parse_args()
    checkout = options.checkout.resolve()
    build = options.build.resolve()
    if not checkout.exists():
        run('git', 'clone', '--filter=blob:none', '--sparse', REPOSITORY, checkout)
        run('git', 'sparse-checkout', 'set', 'sdk', cwd=checkout)
        run('git', 'checkout', '--detach', REVISION, cwd=checkout)
    actual = subprocess.check_output(('git', 'rev-parse', 'HEAD'), cwd=checkout, text=True).strip()
    if actual != REVISION:
        parser.error(f'Expected FidelityFX checkout {REVISION}, found {actual}')

    sdk = checkout / 'sdk'
    patch = Path(__file__).with_name('nge-fsr31-vulkan.patch').resolve()
    applied = subprocess.run(('git', 'apply', '--reverse', '--check', patch), cwd=checkout,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if applied.returncode != 0:
        run('git', 'apply', patch, cwd=checkout)

    extra = options.cmake_arguments
    if extra and extra[0] == '--':
        extra = extra[1:]
    run('cmake', '-S', sdk, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        '-DFFX_API_BACKEND=VK_X64', '-DFFX_FSR3UPSCALER=ON', '-DFFX_SPD=ON', '-DFFX_OF=ON',
        '-DFFX_FI=ON', '-DFFX_AUTO_COMPILE_SHADERS=ON', *extra)
    run('cmake', '--build', build)


if __name__ == '__main__':
    main()
