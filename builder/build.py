#!/usr/bin/env python3
# Copyright 2026 Nostr Game Engine contributors. See ../LICENSE.
"""Build NGEGL and its OpenXR targets. No upstream patch step."""

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

BUILDER = Path(__file__).resolve().parent
ROOT = BUILDER.parent
OUTPUT = ROOT / 'out' / 'builder'
XR = ROOT / 'xr'
HOST = {'Darwin': 'osx', 'Windows': 'windows', 'Linux': 'linux'}.get(platform.system())
CPU = 'arm64' if platform.machine().lower() in ('aarch64', 'arm64') else 'x64'
EXTENSIONS = {'osx': 'dylib', 'windows': 'dll', 'linux': 'so'}
LINUX_SONAME = re.compile(r'lib(?:EGL|GLESv2)\.so(?:\.\d+)+')


def run(*command, cwd=ROOT):
    print('+', subprocess.list2cmdline([str(arg) for arg in command]), flush=True)
    subprocess.run(command, cwd=cwd, check=True)


def bindings(args):
    command = [XR / 'gradlew.bat'] if HOST == 'windows' else ['bash', XR / 'gradlew']
    if args.offline:
        command.append('--offline')
    if args.target == 'quest':
        variant = 'Release' if args.release else 'Debug'
        run(*command, '-PstandaloneAar=true', ':openxr:jar', ':android-native:assemble' + variant, cwd=XR)
        print(XR / 'android-native/build/outputs/aar')
        print(XR / 'openxr/build/libs')
    elif args.target == 'xr-test':
        run(*command, ':openxr:test', cwd=XR)
    else:
        run(*command, ':openxr:jar', cwd=XR)
        print(XR / 'openxr/build/libs')


def native_profile(args):
    ios = args.target.startswith('ios-')
    if args.target == 'android' and (HOST != 'linux' or CPU != 'x64' or args.arch != 'arm64'):
        raise ValueError('Android ARM64 builds require a Linux x64 host')
    if ios and (HOST != 'osx' or args.arch != 'arm64'):
        raise ValueError('iOS requires macOS and arm64')
    if args.target == 'pcxr' and (args.arch != CPU or
                                  (HOST != 'linux' and (HOST, CPU) != ('windows', 'x64'))):
        raise ValueError('PCXR requires native Linux or Windows x64 with OpenXR 1.1')
    if args.fsr and (HOST not in ('linux', 'windows') or args.arch != 'x64'):
        raise ValueError('The FidelityFX Vulkan backend requires Linux or Windows x64')
    name = args.target if ios or args.target == 'android' else HOST
    profile = BUILDER / 'profiles' / f'release-{name}-{args.arch}.gn'
    flags = profile.read_text().rstrip() + '\n'
    if args.target == 'pcxr':
        if len(re.findall(r'^angle_shared_libvulkan = (true|false)$', flags, re.MULTILINE)) != 1:
            raise ValueError(f'Check the Vulkan loader policy in {profile.name}')
        flags = flags.replace('angle_shared_libvulkan = false', 'angle_shared_libvulkan = true')
        flags += 'angle_enable_nge_openxr = true\n'
    if HOST == 'windows' or args.target == 'pcxr':
        # Windows bundles do not include a private Vulkan loader.
        flags += 'angle_use_custom_libvulkan = false\n'
    if HOST == 'osx' and args.metal == 'gles31':
        flags += 'angle_metal_enable_gles31 = true\n'
    if args.fsr:
        include = args.fsr.resolve() / 'sdk/include'
        if not include.is_dir():
            raise ValueError(f'No FidelityFX headers in {include}')
        if HOST == 'windows' and args.fsr_library.suffix.lower() != '.dll':
            raise ValueError('Expected a FidelityFX .dll for Windows')
        if HOST == 'linux' and not re.search(r'\.so(?:\.\d+)*$', args.fsr_library.name):
            raise ValueError('Expected a FidelityFX .so for Linux')
        path = json.dumps(include.as_posix(), ensure_ascii=False).replace('$', '\\$')
        flags += f'angle_nge_fsr31_include_dir = {path}\n'
    if ios:
        metal = subprocess.check_output(['xcrun', '--find', 'metal'], text=True).strip()
        flags += 'angle_metal_toolchain_dir = ' + json.dumps(str(Path(metal).parent)) + '\n'
    return flags


def effect_files(system, effects):
    files = set()
    if effects not in ('base', 'fsr', 'fsr-dlss') or (effects != 'base' and system not in ('linux', 'windows')):
        raise ValueError(f'Unsupported effects profile {system}/{effects}')
    if effects != 'base':
        files.update(['FidelityFX-LICENSE.txt', 'ffx_backend_vk_x64.dll' if system == 'windows'
                      else 'libffx_backend_vk_x64.so'])
    if effects == 'fsr-dlss':
        files.add('NVIDIA-DLSS-LICENSE.txt')
        files.update(['libnge_dlss.dll', 'nvngx_dlss.dll', 'nvngx_dlssd.dll'] if system == 'windows' else
                     ['libnge_dlss.so', 'libnvidia-ngx-dlss.so.310.9.16', 'libnvidia-ngx-dlssd.so.310.9.16'])
    return files


def native(args):
    flags = native_profile(args)
    ios = args.target.startswith('ios-')
    name = f'{args.target}-{HOST}-{args.arch}'
    if HOST == 'osx':
        name += '-' + args.metal
    if args.fsr:
        name += '-fsr'
    out = OUTPUT / name
    out.mkdir(parents=True, exist_ok=True)
    (out / 'args.gn').write_text(flags)
    if HOST == 'windows':
        os.environ.setdefault('DEPOT_TOOLS_WIN_TOOLCHAIN', '0')
    if HOST == 'linux' and args.arch != CPU and args.target != 'android':
        run(sys.executable, 'build/linux/sysroot_scripts/install-sysroot.py', '--arch=' + args.arch)
    tools = {'linux': 'linux64/gn', 'windows': 'win/gn.exe', 'osx': 'mac/gn'}
    gn = ROOT / 'buildtools' / tools[HOST]
    if not gn.is_file():
        raise ValueError('Missing GN. Run the sync command with depot_tools on PATH first.')
    run(gn, 'gen', out, '--fail-on-unused-args')
    if args.generate_only:
        return
    if HOST == 'osx':
        check_metal_profile(gn, out, args.metal)
    ninja = ROOT / 'third_party/ninja' / ('ninja.exe' if HOST == 'windows' else 'ninja')
    libraries = ['libEGL', 'libGLESv2']
    if ios:
        libraries.append('libfeature_support')
    run(ninja, '-C', out, '-j', str(args.jobs), *libraries)
    if args.target == 'android':
        package_android(out, args.version)
        return
    if ios:
        for lib in libraries:
            binary = out / (lib + '.framework') / lib
            run('lipo', binary, '-verify_arch', 'arm64')
            info = subprocess.check_output(['xcrun', 'vtool', '-show-build', binary], text=True)
            expected = 'IOS' if args.target == 'ios-device' else 'IOSSIMULATOR'
            if not re.search(r'platform\s+' + expected + r'\s*$', info, re.MULTILINE):
                raise ValueError(f'Expected {expected} for {binary}')
        (out / 'NGEGL_REVISION').write_text(revision() + '\n')
        print(out)
        return
    if args.target == 'pcxr':
        # Older build directories may still shadow the runtime's Vulkan loader.
        if (out / 'vulkan-1.dll').exists() or any(out.glob('libvulkan.so*')):
            raise ValueError(f'Private Vulkan loader in {out}. Use a clean PCXR output directory.')
        if args.prepared_jni:
            native_dir = XR / 'android-native/src'
            dispatch = native_dir / 'main/generated/native/src/com_onemillionworlds_tamarin_openxrbindings_XR10.c'
            if not dispatch.is_file():
                raise ValueError('Missing generated OpenXR dispatch')
        else:
            bindings(args)
        # Multi-configuration generators normally put DLLs in a Release subdirectory.
        config = ['-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=' + out.as_posix()] if HOST == 'windows' else []
        run('cmake', '-S', XR / 'android-native/src/native', '-B', out / 'jni',
            '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=' + str(out), *config)
        run('cmake', '--build', out / 'jni', '--config', 'Release', '--parallel', str(args.jobs),
            '--target', 'openxrjni')
        jni = out / ('openxrjni.dll' if HOST == 'windows' else 'libopenxrjni.so')
        if not jni.is_file():
            raise ValueError(f'Missing native OpenXR bindings at {jni}')
    if args.fsr:
        library = 'ffx_backend_vk_x64.dll' if HOST == 'windows' else 'libffx_backend_vk_x64.so'
        if args.fsr_library.resolve() != (out / library).resolve():
            shutil.copy2(args.fsr_library, out / library)
        if args.bundle_fsr:
            shutil.copyfile(args.fsr / 'sdk/LICENSE.txt', out / 'FidelityFX-LICENSE.txt')
            if args.dlss_sdk:
                run(sys.executable, ROOT / 'scripts/build_nge_dlss.py', args.dlss_sdk, out)
            profile = 'fsr-dlss' if args.dlss_sdk else 'fsr'
            stage_desktop(out, args.arch, args.metal, args.target == 'pcxr', profile)
    else:
        stage_desktop(out, args.arch, args.metal, args.target == 'pcxr')
    print(f'NGEGL_PATH={out}')


def check_metal_profile(gn, out, profile):
    # Check resolved GN arguments, including any settings inherited through imports.
    for flag, required in [('angle_metal_enable_compute_tests', 'false'),
                           ('angle_metal_enable_gles31', 'true' if profile == 'gles31' else 'false')]:
        value = subprocess.check_output([gn, 'args', out, '--list=' + flag, '--short'],
                                        cwd=ROOT, text=True).strip()
        if value != f'{flag} = {required}':
            raise ValueError('Unexpected Metal profile: ' + value)


def layout(os_name, arch):
    classifier = 'natives-' + ('macos' if os_name == 'osx' else os_name)
    if arch == 'arm64':
        classifier += '-arm64'
    return classifier, Path('native/angle') / os_name / ('x86_64' if arch == 'x64' else arch)


def library_digest(file):
    digest = hashlib.sha256()
    with file.open('rb') as binary:
        for chunk in iter(lambda: binary.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def revision():
    return subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()


def stage_desktop(out, arch, profile, pcxr=False, effects='base'):
    classifier, folder = layout(HOST, arch)
    stage = OUTPUT / ('pcxr' if pcxr else 'artifacts') / classifier / folder
    files = [out / (base + '.' + EXTENSIONS[HOST]) for base in ('libEGL', 'libGLESv2')]
    files.extend(out / name for name in sorted(effect_files(HOST, effects)))
    if pcxr:
        files.append(out / ('openxrjni.dll' if HOST == 'windows' else 'libopenxrjni.so'))
        if HOST == 'windows' and (out / 'openxr_loader.dll').is_file():
            files.append(out / 'openxr_loader.dll')
    if HOST == 'windows':
        for pattern in ('d3dcompiler*.dll', 'dxcompiler*.dll', 'dxil*.dll'):
            files.extend(out.glob(pattern))
    if HOST == 'linux':
        # GN also emits .so.TOC files for incremental linking.
        files.extend(sorted(f for f in out.glob('lib*.so.*') if LINUX_SONAME.fullmatch(f.name)))
    for file in files:
        if not file.is_file() or file.stat().st_size == 0:
            raise ValueError(f'Missing runtime library {file}')
        if HOST == 'osx':
            run('lipo', file, '-verify_arch', folder.name)
    manifest = {'revision': revision(), 'classifier': classifier, 'effects': effects,
                'gn_args': (out / 'args.gn').read_text(),
                'sha256': {f.name: library_digest(f) for f in files}}
    if HOST == 'osx':
        manifest['metal'] = profile
    stage.mkdir(exist_ok=True, parents=True)
    for file in files:
        shutil.copy2(file, stage)
    shutil.copyfile(ROOT / 'LICENSE', stage / 'LICENSE.ANGLE')
    (stage / 'ANGLE_BUILD_MANIFEST.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(stage)


def package_android(out, version):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', version):
        raise ValueError('Invalid Android bundle version')
    # Retain ANGLE's suffix. System EGL and the headset compositor must remain independent.
    files = [out / 'libEGL_angle.so', out / 'libGLESv2_angle.so']
    for path in files:
        with path.open('rb') as binary:
            header = binary.read(20)
        if header[:6] != b'\x7fELF\x02\x01' or header[16:20] != b'\x03\x00\xb7\x00':
            raise ValueError(f'Expected an AArch64 shared library: {path}')
    manifest = {'revision': revision(), 'backend': 'vulkan', 'abi': 'arm64-v8a',
                'sha256': {path.name: library_digest(path) for path in files}}
    destination = OUTPUT / 'dist' / version
    destination.mkdir(parents=True, exist_ok=True)
    artifact = destination / f'ngegl-android-{version}.aar'
    classes = io.BytesIO()
    with zipfile.ZipFile(classes, 'w') as jar:
        jar.writestr('META-INF/MANIFEST.MF', 'Manifest-Version: 1.0\r\n\r\n')
    with tempfile.TemporaryDirectory(dir=destination) as tmp:
        temp = Path(tmp) / artifact.name
        with zipfile.ZipFile(temp, 'w', zipfile.ZIP_DEFLATED) as aar:
            aar.writestr('AndroidManifest.xml',
                         '<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
                         'package="org.ngengine.ngegl"><uses-sdk android:minSdkVersion="29"/></manifest>')
            aar.writestr('classes.jar', classes.getvalue())
            aar.write(ROOT / 'LICENSE', 'META-INF/LICENSE.ANGLE')
            aar.writestr('META-INF/ngegl.json', json.dumps(manifest, indent=2) + '\n')
            for path in files:
                aar.write(path, 'jni/arm64-v8a/' + path.name)
        temp.replace(artifact)
    print(artifact)


def package(args):
    # Read only approved native libraries. Never package out/ or SDK files wholesale.
    if args.artifact is None:
        args.artifact = 'ngegl-pcxr-natives' if args.pcxr else 'ngegl-natives'
    base = args.input or OUTPUT / ('pcxr' if args.pcxr else 'artifacts')
    entries = {}
    combined = []
    dlss = {}
    revisions = set()
    profiles = set()
    for system, extension in EXTENSIONS.items():
        for arch in ('x64', 'arm64'):
            if args.pcxr and (system == 'osx' or arch != 'x64'):
                continue
            classifier, folder = layout(system, arch)
            stage = base / classifier / folder
            if not stage.is_dir() and not args.require_all:
                continue
            manifest = stage / 'ANGLE_BUILD_MANIFEST.json'
            data = json.loads(manifest.read_text())
            if data['classifier'] != classifier:
                raise ValueError(f'Wrong classifier for {manifest}')
            revisions.add(data['revision'])
            if system == 'osx':
                profiles.add(data['metal'])
            required = {'libEGL.' + extension, 'libGLESv2.' + extension}
            effects = data.get('effects', 'base')
            if effects != 'base' and (arch != 'x64' or 'angle_nge_fsr31_include_dir =' not in data['gn_args']):
                raise ValueError(f'Invalid Vulkan effects configuration in {manifest}')
            required.update(effect_files(system, effects))
            if args.pcxr:
                required.add('openxrjni.dll' if system == 'windows' else 'libopenxrjni.so')
                if 'angle_enable_nge_openxr = true' not in data['gn_args'].splitlines():
                    raise ValueError(f'OpenXR was not enabled in {manifest}')
            if not required.issubset(data['sha256']):
                raise ValueError(f'Missing required runtime file in {manifest}')
            files = [manifest, stage / 'LICENSE.ANGLE']
            if args.pcxr and (stage / 'LICENSE.OpenXR').is_file():
                files.append(stage / 'LICENSE.OpenXR')
            for name, digest in data['sha256'].items():
                file = stage / name
                linux_alias = system == 'linux' and LINUX_SONAME.fullmatch(name)
                compiler = system == 'windows' and re.fullmatch(r'(?:d3dcompiler|dxcompiler|dxil)[\w.-]*\.dll', name)
                loader = args.pcxr and system == 'windows' and name == 'openxr_loader.dll'
                if name not in required and not linux_alias and not compiler and not loader:
                    raise ValueError(f'Unexpected library {name}')
                if library_digest(file) != digest:
                    raise ValueError(f'Native library changed since staging: {file}')
                files.append(file)
            entries[classifier] = [(file, folder / file.name) for file in files]
            # Classifiers stay self-contained. Only the multi-platform Maven dependency
            # splits the NVIDIA payload out of the main JAR to fit registry upload limits.
            if args.artifact == 'ngegl-natives' and effects == 'fsr-dlss':
                nvidia = effect_files(system, effects) - effect_files(system, 'fsr')
                dlss[system] = []
                for entry in entries[classifier]:
                    (dlss[system] if entry[0].name in nvidia else combined).append(entry)
            else:
                combined.extend(entries[classifier])
    if len(profiles) > 1:
        raise ValueError('Both macOS classifiers must use the same Metal profile')
    if not entries or len(revisions) != 1:
        raise ValueError('Expected native artifacts from exactly one renderer revision')
    if not all(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', val) for val in (args.artifact, args.version)):
        raise ValueError('Invalid Maven artifact or version')
    dest = OUTPUT / 'dist' / args.version
    dest.mkdir(parents=True, exist_ok=True)
    prefix = f'{args.artifact}-{args.version}'
    with tempfile.TemporaryDirectory(dir=dest) as tmp:
        jars = {f'{prefix}-{classifier}.jar': files for classifier, files in entries.items()}
        jars[f'{prefix}.jar'] = combined
        for system, files in dlss.items():
            jars[f'ngegl-dlss-{system}-{args.version}.jar'] = files
        for name, files in jars.items():
            with zipfile.ZipFile(Path(tmp) / name, 'w', zipfile.ZIP_DEFLATED) as jar:
                for file, location in files:
                    jar.write(file, location)
        if args.artifact == 'ngegl-natives':
            for system in ('linux', 'windows'):
                (dest / f'ngegl-dlss-{system}-{args.version}.jar').unlink(missing_ok=True)
        for old in dest.glob(prefix + '-natives-*.jar'):
            old.unlink()
        for jar in Path(tmp).iterdir():
            jar.replace(dest / jar.name)
    print(dest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    targets = parser.add_subparsers(dest='target', required=True)
    for name, description in (
            ('bindings', 'Generate the OpenXR binding JAR without a native build'),
            ('quest', 'Build the standalone Android GLES AAR and the OpenXR API JAR'),
            ('xr-test', 'Run host-side OpenXR binding tests'),
            ('pcxr', 'Build Vulkan, OpenXR JNI and PCXR bindings on Linux or Windows x64')):
        target = targets.add_parser(name, aliases=['pcvr'] if name == 'pcxr' else [], help=description)
        target.set_defaults(target=name)
        target.add_argument('--offline', action='store_true', help='Use the Gradle cache only')
        if name == 'quest':
            target.add_argument('--release', action='store_true')
        if name == 'pcxr':
            pcxr = target
            target.add_argument('--prepared-jni', action='store_true',
                                help='Reuse generated JNI sources from the XR build')
    desktop = targets.add_parser('desktop', help='Build and stage the native desktop renderer')
    device = targets.add_parser('ios-device', help='Build iOS frameworks')
    simulator = targets.add_parser('ios-simulator', help='Build arm64 simulator frameworks')
    android = targets.add_parser('android', help='Build the Android ARM64 Vulkan AAR on Linux')
    android.add_argument('--version', default='0.0.0-SNAPSHOT')
    android.set_defaults(arch='arm64')
    for target in (desktop, pcxr, device, simulator, android):
        if target != android:
            target.add_argument('--arch', choices=('arm64', 'x64'), default=CPU)
        target.add_argument('-j', '--jobs', type=int, default=4)
        target.add_argument('--generate-only', action='store_true', help='Validate GN and stop before compilation')
        target.set_defaults(fsr=None, metal='gles31')
        if target not in (pcxr, android):
            target.add_argument('--metal', choices=('gles30', 'gles31'), default='gles31')
        if target in (desktop, pcxr):
            target.add_argument('--bundle-fsr', action='store_true', help='Stage the FSR backend and license')
            target.add_argument('--dlss-sdk', type=Path, help='Build and stage the optional DLSS SDK plugin')
            target.add_argument('--fsr', type=Path, help='FidelityFX checkout containing sdk/include')
            target.add_argument('--fsr-library', type=Path, help='Matching Vulkan backend .so or .dll')
    sync = targets.add_parser('sync', help='Use depot_tools to fetch the dependencies of this checkout')
    sync.add_argument('--android', action='store_true', help='Include Android toolchains on Linux x64')
    bundle = targets.add_parser('package', help='Package staged native libraries for Maven')
    bundle.add_argument('version')
    bundle.add_argument('--artifact')
    bundle.add_argument('--input', type=Path)
    bundle.add_argument('--pcxr', '--pcvr', action='store_true', help='Package only OpenXR-enabled PCXR runtimes')
    bundle.add_argument('--require-all', action='store_true', help='Require every classifier for the selected module')
    args = parser.parse_args()
    if args.target == 'package':
        package(args)
    elif args.target == 'sync':
        config = ROOT / '.gclient'
        if args.android and (HOST, CPU) != ('linux', 'x64'):
            parser.error('Sync Android dependencies on Linux x64')
        if not config.is_file():
            # The root is our fork. Only its DEPS are managed by gclient.
            remote = subprocess.run(['git', 'remote', 'get-url', 'origin'], cwd=ROOT,
                                    capture_output=True, text=True).stdout.strip() or str(ROOT)
            platforms = "target_os = ['android']\n" if args.android else ''
            config.write_text(platforms + 'solutions = ' + repr([{
                'name': '.', 'url': remote, 'deps_file': 'DEPS', 'managed': False,
                'custom_vars': {'checkout_angle_cl_deps': False, 'checkout_angle_dawn_deps': False}
            }]) + '\n')
        elif args.android and not re.search(r'''(?m)^\s*target_os\s*=\s*\[[^\]]*['"]android['"]''', config.read_text()):
            parser.error("Add 'android' to target_os in your existing .gclient before syncing")
        run('gclient.bat' if HOST == 'windows' else 'gclient', 'sync', '--no-history')
    elif args.target in ('bindings', 'quest', 'xr-test'):
        bindings(args)
    else:
        if HOST != 'osx' and args.metal != 'gles31':
            parser.error('--metal is specific to Apple targets')
        if not HOST or args.jobs < 1:
            parser.error('Choose a supported build host and a positive job count')
        if bool(args.fsr) != bool(getattr(args, 'fsr_library', None)):
            parser.error('Pass --fsr and --fsr-library together')
        if getattr(args, 'bundle_fsr', False) and not args.fsr:
            parser.error('--bundle-fsr requires --fsr and --fsr-library')
        if getattr(args, 'dlss_sdk', None) and (not args.bundle_fsr or args.target != 'desktop'):
            parser.error('--dlss-sdk requires a desktop --bundle-fsr build')
        if args.fsr and not args.fsr_library.is_file():
            parser.error('Missing FSR backend library')
        native(args)


if __name__ == '__main__':
    try:
        main()
    except (KeyError, ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
