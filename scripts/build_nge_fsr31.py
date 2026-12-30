#!/usr/bin/env python3
# Copyright 2026 Nostr Game Engine contributors.
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Build the optional FidelityFX 3.1 Vulkan module for EGL_NGE_compositor."""

import argparse
from pathlib import Path
import platform
import re
import subprocess


REPOSITORY = 'https://github.com/ychwch/FidelityFX-SDK-Linux.git'
REVISION = '2c90b7f4b877b97e5779aa4d09d338c1e29cb75c'
WINDOWS_REPOSITORY = 'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git'
WINDOWS_REVISION = 'c6efa6bf7f2027b3ec94f28578bb5965eabb9e55'


def run(*arguments, cwd=None):
    subprocess.run(arguments, cwd=cwd, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkout', type=Path, help='Dedicated FidelityFX source directory')
    parser.add_argument('build', type=Path, help='CMake build directory')
    parser.add_argument('cmake_arguments', nargs=argparse.REMAINDER)
    options = parser.parse_args()
    windows = platform.system() == 'Windows'
    if windows and platform.machine().lower() not in ('amd64', 'x86_64'):
        parser.error('The Windows FidelityFX build requires x64')
    revision = WINDOWS_REVISION if windows else REVISION
    checkout = options.checkout.resolve()
    build = options.build.resolve()
    if not checkout.exists():
        if windows:
            run('git', 'clone', '--filter=blob:none', '--sparse', '--depth=1', '--branch',
                'v1.1.4', WINDOWS_REPOSITORY, checkout)
        else:
            run('git', 'clone', '--filter=blob:none', '--sparse', REPOSITORY, checkout)
        run('git', 'sparse-checkout', 'set', 'sdk', cwd=checkout)
        run('git', 'checkout', '--detach', revision, cwd=checkout)
    actual = subprocess.check_output(('git', 'rev-parse', 'HEAD'), cwd=checkout, text=True).strip()
    if actual != revision:
        parser.error(f'Expected FidelityFX checkout {revision}, found {actual}')

    sdk = checkout / 'sdk'
    if windows:
        hook = Path(__file__).with_name('nge-fsr31-windows.cmake').resolve()
        # Let CMake select the installed Visual Studio, as for the OpenXR loader.
        config = ['-A', 'x64', '-DFFX_BUILD_AS_DLL=ON',
                  '-DCMAKE_PROJECT_FidelityFX-SDK_VK_x64_INCLUDE=' + hook.as_posix()]
    else:
        patch = Path(__file__).with_name('nge-fsr31-vulkan.patch').resolve()
        applied = subprocess.run(('git', 'apply', '--reverse', '--check', patch), cwd=checkout,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if applied.returncode != 0:
            run('git', 'apply', patch, cwd=checkout)
        config = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release']

    extra = options.cmake_arguments
    if extra and extra[0] == '--':
        extra = extra[1:]
    run('cmake', '-S', sdk, '-B', build, *config,
        '-DFFX_API_BACKEND=VK_X64', '-DFFX_FSR3UPSCALER=ON', '-DFFX_SPD=ON', '-DFFX_OF=ON',
        '-DFFX_FI=ON', '-DFFX_AUTO_COMPILE_SHADERS=ON', *extra)
    if windows:
        run('cmake', '--build', build, '--config', 'Release', '--target', 'ffx_backend_vk_x64')
        library = build / 'ffx_backend_vk_x64.dll'
        exports = subprocess.check_output(['dumpbin', '/exports', library], text=True, errors='replace')
        source = hook.parents[1] / 'src/libANGLE/renderer/vulkan/CompositorFsr31.cpp'
        required = set(re.findall(r'NGE_FFX_LOAD\(\w+, (ffx\w+)\);', source.read_text()))
        missing = required.difference(re.findall(r'\bffx\w+\b', exports))
        if not required or missing:
            parser.error(f'Cannot verify the FidelityFX exports in {library}. Missing {sorted(missing)}')
        print(library)
    else:
        run('cmake', '--build', build)


if __name__ == '__main__':
    main()
