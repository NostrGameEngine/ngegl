"""Contract checks for the build driver. No toolchains or network required."""

import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import build


class BuilderTests(unittest.TestCase):
    def setUp(self):
        tree = tempfile.TemporaryDirectory()
        self.addCleanup(tree.cleanup)
        self.output = Path(tree.name)
        self.artifacts = self.output / 'artifacts'
        for key, value in [('OUTPUT', self.output), ('HOST', 'linux'), ('CPU', 'x64'), ('ROOT', self.output / 'renderer')]:
            override = patch.object(build, key, value)
            override.start()
            self.addCleanup(override.stop)

    def invoke(self, *args):
        with patch('sys.argv', ['build.py', *args]):
            build.main()

    def test_native_uses_current_source_and_isolates_pcxr(self):
        with patch.object(build, 'run') as command, patch.object(Path, 'is_file', return_value=True):
            for target in ('desktop', 'pcxr'):
                self.invoke(target, '--generate-only')
            self.assertEqual(len(command.call_args_list), 2)
            for call in command.call_args_list:
                self.assertEqual(call.args[0], build.ROOT / 'buildtools/linux64/gn')
                self.assertEqual(call.args[1], 'gen')
        desktop, pcxr = [(self.output / (name + '-linux-x64/args.gn')).read_text()
                         for name in ('desktop', 'pcxr')]
        self.assertNotIn('angle_enable_nge_openxr', desktop)
        self.assertIn('angle_shared_libvulkan = false', desktop)
        self.assertIn('angle_enable_nge_openxr = true', pcxr)
        self.assertIn('angle_shared_libvulkan = true', pcxr)
        self.assertNotIn('angle_shared_libvulkan = false', pcxr)
        self.assertIn('angle_use_custom_libvulkan = false', pcxr)

    def test_platform_profiles(self):
        for profile in (build.BUILDER / 'profiles').glob('release-*.gn'):
            with self.subTest(profile=profile.name):
                flags = profile.read_text().splitlines()
                self.assertIn('angle_enable_gl = false', flags)
                self.assertIn('angle_enable_gl_desktop_backend = false', flags)
                self.assertIn('angle_enable_wgpu = false', flags)
                self.assertNotIn('angle_enable_d3d9 = true', flags)
                if profile.name.startswith(('release-osx-', 'release-ios-')):
                    self.assertIn('angle_enable_metal = true', flags)
                    self.assertIn('angle_enable_vulkan = false', flags)
                else:
                    self.assertIn('angle_enable_vulkan = true', flags)
                self.assertEqual('angle_enable_d3d11 = true' in flags, 'windows' in profile.name)

    def test_android_vulkan_is_independent_of_quest(self):
        build.ROOT.mkdir()
        (build.ROOT / 'LICENSE').write_text('license')
        with patch.object(build, 'run'), patch.object(build.subprocess, 'run') as git:
            git.return_value.stdout = 'origin'
            self.invoke('sync', '--android')
            self.assertIn("target_os = ['android']", (build.ROOT / '.gclient').read_text())
        out = self.output / 'android-linux-arm64'
        out.mkdir()
        binaries = ['libGLESv2_angle.so', 'libEGL_angle.so']
        for name in binaries:
            (out / name).write_bytes(b'\x7fELF\x02\x01' + bytes(10) + b'\x03\x00\xb7\x00')
        (out / 'libopenxrjni.so').write_bytes(b'not for this target')
        tool = build.ROOT / 'buildtools/linux64/gn'
        tool.parent.mkdir(parents=True)
        tool.touch()
        with patch.object(build, 'run') as command, patch.object(build, 'revision', return_value='abc'):
            self.invoke('android', '--version', '2.0')
            self.assertEqual(command.call_count, 2)
            self.assertIn('target_os = "android"', (out / 'args.gn').read_text())
            self.assertIn('angle_enable_vulkan = true', (out / 'args.gn').read_text())
            with zipfile.ZipFile(self.output / 'dist/2.0/ngegl-android-2.0.aar') as aar:
                self.assertEqual(sorted(n for n in aar.namelist() if n.startswith('jni/')),
                                 sorted('jni/arm64-v8a/' + n for n in binaries))
                self.assertIn(b'minSdkVersion="29"', aar.read('AndroidManifest.xml'))
                self.assertEqual(json.loads(aar.read('META-INF/ngegl.json'))['backend'], 'vulkan')
            (out / binaries[0]).write_bytes(b'not a shared object')
            with self.assertRaisesRegex(ValueError, 'AArch64'):
                self.invoke('android')

    def test_quest_uses_local_gles_bindings_only(self):
        with patch.object(build, 'run') as run:
            self.invoke('quest', '--offline')
            run.assert_called_once_with('bash', build.XR / 'gradlew', '--offline',
                                        '-PstandaloneAar=true', ':openxr:jar', ':android-native:assembleDebug', cwd=build.XR)

    @patch.object(build, 'stage_desktop')
    def test_pcxr_builds_bindings_before_jni(self, stage):
        with patch.object(build, 'run') as command, patch.object(Path, 'is_file', return_value=True):
            self.invoke('pcxr')
        commands = [call.args for call in command.call_args_list]
        self.assertEqual(commands[2], ('bash', build.XR / 'gradlew', ':openxr:jar'))
        self.assertIn('openxrjni', commands[-1])
        stage.assert_called_once_with(self.output / 'pcxr-linux-x64', 'x64', 'gles31', True)

    def test_pcxr_bundle_requires_a_matching_renderer_and_jni(self):
        for host, extension, binding in [('linux', 'so', 'libopenxrjni.so'),
                                         ('windows', 'dll', 'openxrjni.dll')]:
            out = self.output / host
            out.mkdir()
            (out / 'args.gn').write_text('angle_enable_nge_openxr = true')
            for name in ('libEGL.' + extension, 'libGLESv2.' + extension, binding):
                (out / name).write_bytes(b'test')
            (out / 'vulkan-1.dll').write_bytes(b'wrong loader')
            build.ROOT.mkdir(exist_ok=True)
            (build.ROOT / 'LICENSE').write_text('license')
            with patch.object(build, 'HOST', host), patch.object(build, 'revision', return_value='abc'):
                build.stage_desktop(out, 'x64', 'gles31', True)
        self.invoke('package', '--pcxr', '--require-all', '1.0')
        with zipfile.ZipFile(self.output / 'dist/1.0/ngegl-pcxr-natives-1.0.jar') as jar:
            self.assertIn('native/angle/linux/x86_64/libopenxrjni.so', jar.namelist())
            self.assertIn('native/angle/windows/x86_64/openxrjni.dll', jar.namelist())
            self.assertNotIn('vulkan-1.dll', ' '.join(jar.namelist()))
        self.assertFalse(self.artifacts.exists())
        jni = next((self.output / 'pcxr').rglob('libopenxrjni.so'))
        jni.write_bytes(b'broken')
        with self.assertRaisesRegex(ValueError, 'changed since staging'):
            self.invoke('package', '--pcxr', '1.0')

    def test_pcxr_rejects_stale_private_loader(self):
        out = self.output / 'pcxr-linux-x64'
        out.mkdir()
        loader = out / 'libvulkan.so.1'
        loader.touch()
        with patch.object(build, 'run'), patch.object(Path, 'is_file', return_value=True):
            with self.assertRaisesRegex(ValueError, 'Private Vulkan loader'):
                self.invoke('pcxr')
        self.assertTrue(loader.exists())

    def test_windows_fsr_and_openxr_staging(self):
        sdk = self.output / 'AMD $SDK'
        (sdk / 'sdk/include').mkdir(parents=True)
        dll = sdk / 'backend.dll'
        dll.write_bytes(b'ffx')
        gn = build.ROOT / 'buildtools/win/gn.exe'
        gn.parent.mkdir(parents=True)
        gn.touch()
        pcxr = self.output / 'pcxr-windows-x64-fsr'
        pcxr.mkdir()
        with patch.object(build, 'HOST', 'windows'), patch.object(build, 'run') as command:
            options = ['--fsr', str(sdk), '--fsr-library', str(dll)]
            self.invoke('desktop', *options)
            desktop = self.output / 'desktop-windows-x64-fsr'
            self.assertNotIn('angle_enable_nge_openxr', (desktop / 'args.gn').read_text())
            loader = pcxr / 'vulkan-1.dll'
            loader.touch()
            with self.assertRaisesRegex(ValueError, 'Private Vulkan loader'):
                self.invoke('pcxr', *options)
            loader.unlink()
            with self.assertRaisesRegex(ValueError, 'Missing native OpenXR'):
                self.invoke('pcxr', *options)
            (pcxr / 'openxrjni.dll').touch()
            self.invoke('pcxr', *options)
            commands = [call.args for call in command.call_args_list]
            self.assertEqual(commands[-4][0], build.ROOT / 'third_party/ninja/ninja.exe')
            self.assertEqual(commands[-3][0], build.XR / 'gradlew.bat')
            self.assertIn('-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=' + pcxr.as_posix(), commands[-2])
            self.assertIn('Release', commands[-1])
        flags = (pcxr / 'args.gn').read_text()
        self.assertIn('angle_enable_nge_openxr = true', flags)
        self.assertIn('angle_use_custom_libvulkan = false', flags)
        self.assertEqual(flags.count('angle_shared_libvulkan = true'), 1)
        for out in (pcxr, desktop):
            self.assertIn(r'AMD \$SDK/sdk/include', (out / 'args.gn').read_text())
            self.assertIn('angle_use_custom_libvulkan = false', (out / 'args.gn').read_text())
            self.assertEqual((out / 'ffx_backend_vk_x64.dll').read_bytes(), dll.read_bytes())
        self.assertFalse(self.artifacts.exists())

    def test_explicit_vulkan_bundle_includes_licenses_and_rejects_missing_effects(self):
        out = self.output / 'vulkan'
        out.mkdir()
        (out / 'args.gn').write_text('angle_nge_fsr31_include_dir = "sdk/include"')
        build.ROOT.mkdir()
        (build.ROOT / 'LICENSE').write_text('license')
        files = build.effect_files('linux', 'fsr-dlss') | {'libEGL.so', 'libGLESv2.so'}
        for name in files:
            (out / name).write_bytes(b'test')
        with patch.object(build, 'revision', return_value='abc'):
            build.stage_desktop(out, 'x64', 'gles31', effects='fsr-dlss')
        self.invoke('package', '1.0')
        dist = self.output / 'dist/1.0'
        runtime = dist / 'ngegl-dlss-linux-1.0.jar'
        with zipfile.ZipFile(dist / 'ngegl-natives-1.0.jar') as main, zipfile.ZipFile(runtime) as dlss:
            self.assertEqual({Path(entry).name for entry in dlss.namelist()},
                             {'NVIDIA-DLSS-LICENSE.txt', 'libnge_dlss.so', 'libnvidia-ngx-dlss.so.310.9.16',
                              'libnvidia-ngx-dlssd.so.310.9.16'})
            self.assertIn('native/angle/linux/x86_64/FidelityFX-LICENSE.txt', main.namelist())
            self.assertIn('native/angle/linux/x86_64/libffx_backend_vk_x64.so', main.namelist())
            self.assertTrue(set(main.namelist()).isdisjoint(dlss.namelist()))
            with zipfile.ZipFile(dist / 'ngegl-natives-1.0-natives-linux.jar') as classifier:
                self.assertEqual(set(classifier.namelist()), set(main.namelist()) | set(dlss.namelist()))
        self.assertFalse((dist / 'ngegl-dlss-windows-1.0.jar').exists())
        manifest = next(self.artifacts.rglob('ANGLE_BUILD_MANIFEST.json'))
        data = json.loads(manifest.read_text())
        del data['sha256']['NVIDIA-DLSS-LICENSE.txt']
        manifest.write_text(json.dumps(data))
        with self.assertRaisesRegex(ValueError, 'Missing'):
            self.invoke('package', '1.0')
        # A local rebuild without DLSS must not publish the previous profile's dependencies.
        with patch.object(build, 'revision', return_value='abc'):
            build.stage_desktop(out, 'x64', 'gles31', effects='fsr')
        self.invoke('package', '1.0')
        self.assertFalse(runtime.exists())

    def test_prepared_pcxr_skips_composite_build(self):
        xr = self.output / 'xr'
        dispatch = xr / 'android-native/src/main/generated/native/src'
        dispatch.mkdir(parents=True)
        (dispatch / 'com_onemillionworlds_tamarin_openxrbindings_XR10.c').write_text('/* test */')
        with patch.object(build, 'XR', xr), patch.object(build, 'run') as command, \
                patch.object(build, 'stage_desktop'), patch.object(Path, 'is_file', return_value=True):
            self.invoke('pcxr', '--prepared-jni')
        self.assertIn('openxrjni', command.call_args_list[-1].args)
        self.assertNotIn('gradlew', str(command.call_args_list))

    def test_windows_desktop_uses_system_loader_without_optional_effects(self):
        with patch.object(build, 'HOST', 'windows'), patch.object(build, 'run'), \
                patch.object(Path, 'is_file', return_value=True):
            for arch in ('x64', 'arm64'):
                self.invoke('desktop', '--arch', arch, '--generate-only')
                flags = (self.output / f'desktop-windows-{arch}/args.gn').read_text()
                self.assertIn('angle_enable_vulkan = true', flags)
                self.assertNotIn('angle_enable_d3d9', flags)
                self.assertIn('angle_use_custom_libvulkan = false', flags)
                self.assertNotIn('angle_enable_nge_openxr', flags)
                self.assertNotIn('angle_nge_fsr31_include_dir', flags)

    def test_linux_fsr_accepts_versioned_shared_libraries(self):
        (self.output / 'sdk/include').mkdir(parents=True)
        library = self.output / 'backend.so.1.1.4'
        library.write_bytes(b'ffx')
        (build.ROOT / 'buildtools/linux64').mkdir(parents=True)
        (build.ROOT / 'buildtools/linux64/gn').touch()
        with patch.object(build, 'run'):
            self.invoke('desktop', '--fsr', str(self.output), '--fsr-library', str(library))
        out = self.output / 'desktop-linux-x64-fsr'
        self.assertEqual((out / 'libffx_backend_vk_x64.so').read_bytes(), library.read_bytes())
        self.assertIn('angle_shared_libvulkan = false', (out / 'args.gn').read_text())

    def test_windows_refuses_foreign_fsr_and_cross_pcxr(self):
        (self.output / 'sdk/include').mkdir(parents=True)
        wrong_backend = self.output / 'backend.so'
        wrong_backend.touch()
        with patch.object(build, 'HOST', 'windows'):
            with self.assertRaisesRegex(ValueError, 'FidelityFX .dll'):
                self.invoke('desktop', '--fsr', str(self.output), '--fsr-library', str(wrong_backend))
            with self.assertRaisesRegex(ValueError, 'PCXR requires'):
                self.invoke('pcxr', '--arch', 'arm64', '--generate-only')
            with patch.object(build, 'CPU', 'arm64'), self.assertRaisesRegex(ValueError, 'PCXR requires'):
                self.invoke('pcxr', '--generate-only')

    def stage(self, system, cpu, revision='abc'):
        name, folder = build.layout(system, cpu)
        path = self.artifacts / name / folder
        path.mkdir(parents=True)
        (path / 'LICENSE.ANGLE').write_text('License')
        (path / 'excluded.txt').write_text('private')
        hashes = {}
        for lib in ('libEGL', 'libGLESv2'):
            file = path / (lib + '.' + build.EXTENSIONS[system])
            file.write_bytes(lib.encode())
            hashes[file.name] = hashlib.sha256(file.read_bytes()).hexdigest()
        (path / 'ANGLE_BUILD_MANIFEST.json').write_text(json.dumps({
            'sha256': hashes, 'classifier': name, 'revision': revision, 'metal': 'gles31'}))
        return path

    def test_existing_dependency_configuration_is_preserved(self):
        build.ROOT.mkdir()
        config = build.ROOT / '.gclient'
        config.write_text('# local settings')
        with patch.object(build, 'run') as command:
            self.invoke('sync')
            command.assert_called_once_with('gclient', 'sync', '--no-history')
        self.assertEqual(config.read_text(), '# local settings')

    def test_apple_profiles_cannot_be_mixed(self):
        self.stage('osx', 'arm64')
        path = self.stage('osx', 'x64') / 'ANGLE_BUILD_MANIFEST.json'
        path.write_text(path.read_text().replace('gles31', 'gles30'))
        with self.assertRaisesRegex(ValueError, 'Metal profile'):
            self.invoke('package', '1.0')

    def test_native_and_combined_jars_keep_runtime_paths(self):
        for system in build.EXTENSIONS:
            for cpu in ('arm64', 'x64'):
                self.stage(system, cpu)
        self.invoke('package', '1.0', '--require-all')
        jars = self.output / 'dist/1.0'
        self.assertEqual(len(list(jars.glob('*.jar'))), 7)
        with zipfile.ZipFile(jars / 'ngegl-natives-1.0.jar') as jar:
            self.assertEqual(len(jar.namelist()), 24)
            self.assertIn('native/angle/osx/arm64/libEGL.dylib', jar.namelist())
            self.assertIn('native/angle/linux/x86_64/libGLESv2.so', jar.namelist())
        with zipfile.ZipFile(jars / 'ngegl-natives-1.0-natives-windows.jar') as jar:
            self.assertEqual(len(jar.namelist()), 4)
            self.assertIn('native/angle/windows/x86_64/libEGL.dll', jar.namelist())

    def test_linux_staging_skips_linker_files_and_private_loader(self):
        out = self.output / 'renderer'
        out.mkdir()
        (out / 'LICENSE').write_text('License')
        (out / 'args.gn').write_text('target_cpu = "x64"')
        libraries = {'libEGL.so', 'libGLESv2.so', 'libEGL.so.1', 'libGLESv2.so.2.0'}
        for name in libraries | {'libEGL.so.TOC', 'libGLESv2.so.2.TOC', 'libvulkan.so.1'}:
            (out / name).write_bytes(b'runtime')
        with patch.object(build.subprocess, 'check_output', return_value='abc'):
            build.stage_desktop(out, 'x64', 'gles31')
        self.invoke('package', '1.0')
        with zipfile.ZipFile(self.output / 'dist/1.0/ngegl-natives-1.0.jar') as jar:
            names = {Path(path).name for path in jar.namelist()}
            self.assertEqual(names, libraries | {'LICENSE.ANGLE', 'ANGLE_BUILD_MANIFEST.json'})

    def test_optional_libraries_are_platform_specific(self):
        for system, valid, unexpected in [('linux', 'libEGL.so.1', 'dxcompiler.dll'),
                                          ('windows', 'dxil.dll', 'libGLESv2.so.2')]:
            stage = self.stage(system, 'x64')
            manifest = stage / 'ANGLE_BUILD_MANIFEST.json'
            data = json.loads(manifest.read_text())
            for name in (valid, unexpected):
                (stage / name).write_bytes(b'optional')
                data['sha256'][name] = hashlib.sha256(b'optional').hexdigest()
                manifest.write_text(json.dumps(data))
                if name == valid:
                    self.invoke('package', '1.0')
                else:
                    with self.assertRaisesRegex(ValueError, 'Unexpected library'):
                        self.invoke('package', '1.0')
                    del data['sha256'][name]
                    manifest.write_text(json.dumps(data))

    def test_mixed_or_modified_artifacts_fail(self):
        first = self.stage('linux', 'x64')
        with self.assertRaises(FileNotFoundError):
            self.invoke('package', '1.0', '--require-all')
        self.stage('osx', 'arm64', revision='different')
        with self.assertRaisesRegex(ValueError, 'one renderer revision'):
            self.invoke('package', '1.0')
        (first / 'libEGL.so').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'changed since staging'):
            self.invoke('package', '1.0')
        self.assertFalse((self.output / 'dist').exists())


if __name__ == '__main__':
    unittest.main()
