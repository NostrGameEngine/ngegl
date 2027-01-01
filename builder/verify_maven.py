#!/usr/bin/env python3
"""Check the downloadable Maven repository, including timestamped snapshots."""

from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
import zipfile

from build import OUTPUT, effect_files, layout

GROUP = 'org.ngengine'
XR = GROUP + '.xr'


def publication(repo, group, artifact, version, dependencies=()):
    folder = repo / group.replace('.', '/') / artifact / version
    pom, = folder.glob('*.pom')
    project = ET.parse(pom)
    for field, expected in [('groupId', group), ('artifactId', artifact), ('version', version)]:
        if project.findtext('{*}' + field) != expected:
            raise ValueError(f'Wrong {field} in {pom}')
    actual = set()
    for dep in project.findall('{*}dependencies/{*}dependency'):
        gav = tuple(dep.findtext('{*}' + key) for key in ('groupId', 'artifactId', 'version'))
        if gav[2] in (None, '', '0', 'unspecified'):
            raise ValueError(f'Unresolved dependency in {pom}: {gav}')
        actual.add(gav)
    if artifact in ('xr-openxr', 'xr-android') and any(
            group == GROUP or group == XR and name != 'xr-openxr' for group, name, _ in actual):
        raise ValueError(f'Unexpected host dependency in {pom}')
    if not set(dependencies).issubset(actual):
        raise ValueError(f'Missing dependency in {pom}: {set(dependencies) - actual}')
    extension = 'aar' if artifact in ('xr-android', 'ngegl-android') else 'jar'
    if project.findtext('{*}packaging', 'jar') != extension:
        raise ValueError(f'Unexpected packaging in {pom}')
    if version.endswith('-SNAPSHOT') and not (folder / 'maven-metadata.xml').is_file():
        raise ValueError(f'Missing snapshot metadata in {folder}')
    main = pom.with_suffix('.' + extension)
    # Keep each PUT below the registry's upload budget, including classifiers.
    for binary in folder.iterdir():
        if binary.suffix in ('.jar', '.aar') and binary.stat().st_size >= 100_000_000:
            raise ValueError(f'Native archive exceeds the 100 MB upload budget: {binary}')
    with zipfile.ZipFile(main) as archive:
        if not archive.namelist() or archive.testzip():
            raise ValueError(f'Empty or damaged archive: {main}')
    print(f'{group}:{artifact}:{version}')
    return main


def verify(repo, version):
    with zipfile.ZipFile(publication(repo, XR, 'xr-openxr', version)) as bindings:
        bindings.getinfo('org/ngengine/xr/openxr/OpenXrVulkan.class')
        bindings.getinfo('com/onemillionworlds/tamarin/openxrbindings/XR10.class')
        if any(name.endswith(('/OpenXrDisplay.class', '/OpenXrSession.class', '/xr/XrSession.class'))
               for name in bindings.namelist()):
            raise ValueError('The binding JAR must not include host adapters')
    android = publication(repo, XR, 'xr-android', version, [
        (XR, 'xr-openxr', version), ('org.khronos.openxr', 'openxr_loader_for_android', '1.1.63')])
    with zipfile.ZipFile(android) as archive:
        archive.getinfo('jni/arm64-v8a/libopenxrjni.so')
        archive.getinfo('classes.jar')
        if any(name.endswith('_angle.so') for name in archive.namelist()):
            raise ValueError('Quest must use native GLES')
        if 'jni/arm64-v8a/libopenxr_loader.so' in archive.namelist():
            raise ValueError('The Maven AAR must not duplicate the Khronos loader')
    with zipfile.ZipFile(publication(repo, GROUP, 'ngegl-android', version)) as mobile:
        info = json.loads(mobile.read('META-INF/ngegl.json'))
        mobile.getinfo('AndroidManifest.xml')
        mobile.getinfo('classes.jar')
        revisions = {info['revision']}
        expected = {'libEGL_angle.so', 'libGLESv2_angle.so'}
        if info['backend'] != 'vulkan' or info['abi'] != 'arm64-v8a' or set(info['sha256']) != expected:
            raise ValueError('Unexpected Android target')
        if {path for path in mobile.namelist() if path.startswith('jni/')} != {'jni/arm64-v8a/' + n for n in expected}:
            raise ValueError('Invalid Android native payload')
        for lib in expected:
            if hashlib.sha256(mobile.read('jni/arm64-v8a/' + lib)).hexdigest() != info['sha256'][lib]:
                raise ValueError(f'Invalid Android library: {lib}')
    for pcxr in (False, True):
        module = 'ngegl-pcxr-natives' if pcxr else 'ngegl-natives'
        main = publication(repo, GROUP, module, version)
        expected = set()
        with ExitStack() as stack:
            combined = stack.enter_context(zipfile.ZipFile(main))
            for system in (['linux', 'windows'] if pcxr else ['linux', 'windows', 'osx']):
                for cpu in (['x64'] if pcxr else ['x64', 'arm64']):
                    classifier, folder = layout(system, cpu)
                    part = main.with_name(f'{main.stem}-{classifier}.jar')
                    with zipfile.ZipFile(part) as jar:
                        path = (folder / 'ANGLE_BUILD_MANIFEST.json').as_posix()
                        manifest = json.loads(jar.read(path))
                        revisions.add(manifest['revision'])
                        if manifest['classifier'] != classifier or jar.read(path) != combined.read(path):
                            raise ValueError(f'Wrong classifier in {part}')
                        nvidia = set()
                        if not pcxr and manifest.get('effects') == 'fsr-dlss':
                            runtime = f'ngegl-dlss-{system}'
                            expected.add((GROUP, runtime, version, 'runtime'))
                            dlss = stack.enter_context(zipfile.ZipFile(publication(repo, GROUP, runtime, version)))
                            nvidia = effect_files(system, 'fsr-dlss') - effect_files(system, 'fsr')
                            paths = {(folder / name).as_posix() for name in nvidia}
                            if (set(dlss.namelist()) != paths or paths.intersection(combined.namelist())
                                    or not nvidia.issubset(manifest['sha256'])):
                                raise ValueError(f'Incorrect DLSS payload for {runtime}')
                        for name, digest in manifest['sha256'].items():
                            source = dlss if name in nvidia else combined
                            for archive in (jar, source):
                                if hashlib.sha256(archive.read((folder / name).as_posix())).hexdigest() != digest:
                                    raise ValueError(f'Invalid {name} in {archive.filename}')
        dependencies = ET.parse(main.with_suffix('.pom')).findall('{*}dependencies/{*}dependency')
        actual = {tuple(dep.findtext('{*}' + key) for key in ('groupId', 'artifactId', 'version', 'scope'))
                  for dep in dependencies}
        if actual != expected:
            raise ValueError(f'Wrong runtime dependencies for {module}: {actual}, expected {expected}')
    with zipfile.ZipFile(publication(repo, GROUP, 'ngegl-ios', version)) as ios:
        info = json.loads(ios.read('lib/ios/ANGLE_IOS_BUILD_MANIFEST.json'))
        revisions.add(info['revision'])
        for name in ('libEGL', 'libGLESv2', 'libfeature_support'):
            for arch in ('ios-arm64', 'ios-arm64-simulator'):
                path = f'{name}.xcframework/{arch}/{name}.framework/{name}'
                if hashlib.sha256(ios.read('lib/ios/' + path)).hexdigest() != info['xcframeworks'][path]:
                    raise ValueError(f'Invalid iOS slice: {path}')
    if len(revisions) != 1 or (os.getenv('GITHUB_SHA') and os.environ['GITHUB_SHA'] not in revisions):
        raise ValueError(f'Unexpected native revisions: {revisions}')


if __name__ == '__main__':
    verify(OUTPUT / 'maven', sys.argv[1])
