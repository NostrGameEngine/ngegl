#!/usr/bin/env python3
"""Package matching arm64 device and simulator frameworks into an iOS Maven JAR."""

import json
from pathlib import Path
import plistlib
import re
import shutil
import sys
import tempfile
import zipfile

from build import OUTPUT, ROOT, library_digest, revision, run

HEADERS = {
    'libEGL': ['include/EGL', 'include/KHR'],
    'libGLESv2': ['include/GLES', 'include/GLES2', 'include/GLES3', 'include/KHR'],
    'libfeature_support': ['src/feature_support_util/feature_support_util.h', 'include/export.h'],
}


def package(version):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', version):
        raise ValueError('Invalid iOS bundle version')
    commit = revision()
    destination = OUTPUT / 'dist' / version
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination) as tmp:
        work = Path(tmp)
        frameworks = work / 'lib/ios'
        frameworks.mkdir(parents=True)
        for name, headers in HEADERS.items():
            command = ['xcodebuild', '-create-xcframework']
            for target in ('device', 'simulator'):
                source = OUTPUT / f'ios-{target}-osx-arm64-gles31'
                if (source / 'NGEGL_REVISION').read_text().strip() != commit:
                    raise ValueError(f'Build both iOS slices from {commit}')
                framework = work / target / f'{name}.framework'
                shutil.copytree(source / framework.name, framework)
                for header in headers:
                    path = ROOT / header
                    dest = framework / 'Headers' / path.name
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    if path.is_dir():
                        shutil.copytree(path, dest, dirs_exist_ok=True)
                    else:
                        shutil.copy2(path, dest)
                info = framework / 'Info.plist'
                metadata = plistlib.loads(info.read_bytes())
                metadata['CFBundleShortVersionString'] = '1.0'
                info.write_bytes(plistlib.dumps(metadata))
                command.extend(['-framework', framework])
            run(*command, '-output', frameworks / f'{name}.xcframework')
        files = sorted(path for path in frameworks.rglob('*') if path.is_file())
        manifest = {'revision': commit, 'profile': 'gles31', 'minimum_ios': '18.0',
                    'xcframeworks': {path.relative_to(frameworks).as_posix(): library_digest(path)
                                     for path in files}}
        jar = work / f'ngegl-ios-{version}.jar'
        with zipfile.ZipFile(jar, 'w', zipfile.ZIP_DEFLATED) as out:
            for path in files:
                out.write(path, path.relative_to(work))
            out.writestr('lib/ios/ANGLE_IOS_BUILD_MANIFEST.json', json.dumps(manifest, indent=2) + '\n')
            out.write(ROOT / 'LICENSE', 'META-INF/LICENSE.ANGLE')
        jar.replace(destination / jar.name)


if __name__ == '__main__':
    package(sys.argv[1])
