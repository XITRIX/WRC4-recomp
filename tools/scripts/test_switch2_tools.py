#!/usr/bin/env python3
"""Host regressions for source preparation and both Switch package layouts."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

SCRIPTS=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('package_switch2',SCRIPTS/'package_switch2.py')
package=importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)

class Switch2Tools(unittest.TestCase):
    def test_crlf_patch_applies_without_weakening_context_checks(self):
        with tempfile.TemporaryDirectory(prefix='wrc4 patch ') as tmp:
            root=Path(tmp)
            subprocess.run(['git','init','-q',str(root)],check=True)
            source=root/'file.txt'; source.write_bytes(b'one\ntwo\nthree\n')
            diff=root/'change.patch'
            diff.write_bytes(b'diff --git a/file.txt b/file.txt\r\n--- a/file.txt\r\n+++ b/file.txt\r\n@@ -1,3 +1,3 @@\r\n one\r\n-two\r\n+changed\r\n three\r\n')
            command=[sys.executable,str(SCRIPTS/'apply_source_patch.py'),str(root),str(diff)]
            subprocess.run(command,check=True,capture_output=True)
            self.assertEqual(source.read_bytes(),b'one\nchanged\nthree\n')
            subprocess.run(command+['--reverse-check'],check=True,capture_output=True)
            source.write_bytes(b'unrelated\nchanged\nthree\n')
            result=subprocess.run(command+['--reverse-check'],capture_output=True)
            self.assertNotEqual(result.returncode,0)
            self.assertEqual(source.read_bytes(),b'unrelated\nchanged\nthree\n')

    def test_game_helper_uses_isolated_overlay_and_caps_jobs(self):
        import os
        import shutil
        with tempfile.TemporaryDirectory(prefix='wrc4 helper ') as tmp:
            root=Path(tmp)
            scripts=root/'tools/scripts';scripts.mkdir(parents=True)
            shutil.copyfile(SCRIPTS/'build_switch2.sh',scripts/'build_switch2.sh')
            (root/'generated').mkdir();(root/'generated/sources.txt').write_text('synthetic.c\n')
            sdk=root/'sdk';(sdk/'libounce/cmake').mkdir(parents=True)
            (sdk/'libounce/cmake/Switch2.cmake').write_text('# synthetic SDK seam\n')
            commands=root/'commands';commands.mkdir()
            log=root/'calls.txt'
            for name in ('cmake','python3','ninja'):
                f=commands/name
                f.write_text('#!/bin/sh\nprintf "%s\\n" "$0 $*" >> "$CALL_LOG"\n')
                f.chmod(0o755)
            build=root/'isolated-output';deps=root/'read-only-deps'
            env=dict(os.environ,DEVKITPRO=str(sdk),CALL_LOG=str(log),
                     PATH=str(commands)+os.pathsep+os.environ['PATH'],WRC4_BUILD_JOBS='16',
                     WRC4_SWITCH2_BUILD_DIR=str(build),WRC4_SWITCH2_BASE_DEPS=str(deps))
            subprocess.run(['bash',str(scripts/'build_switch2.sh'),'game'],env=env,check=True)
            calls=log.read_text()
            self.assertIn('--preset switch2 -B '+str(build),calls)
            self.assertIn('-DWRC4_DEPS_DIR='+str(deps),calls)
            self.assertIn('--target wrc4_nro -j2',calls)
            self.assertIn('--build-dir '+str(build),calls)

    @staticmethod
    def make_build(root, platform='switch2'):
        build=root/('build/switch2' if platform=='switch2' else 'build/switch-dxvk')
        build.mkdir(parents=True,exist_ok=True)
        toolchain='/sdk/libounce/cmake/Switch2.cmake' if platform=='switch2' else '/sdk/cmake/Switch.cmake'
        (build/'CMakeCache.txt').write_text('CMAKE_TOOLCHAIN_FILE:FILEPATH='+toolchain+'\n')
        data=bytearray(128);data[16:20]=b'NRO0';data[24:28]=(128).to_bytes(4,'little')
        for name in ['wrc4.nro','wrc4_dx11_probe.nro']:(build/name).write_bytes(data)
        return build

    def test_both_platforms_use_d3d9_and_exclude_stale_assets_and_settings(self):
        with tempfile.TemporaryDirectory(prefix='wrc4 package ') as tmp:
            root=Path(tmp)
            for platform in ['switch','switch2']:
                self.make_build(root,platform)
                old=root/('build/package/'+platform+'/sd/switch/wrc4')
                old.mkdir(parents=True)
                for name in ['env.txt','wrc4.dx11-shaders','savegame','CARS.MIX']:
                    (old/name).write_bytes(b'old installation data')
                with patch.object(package,'ROOT',root),contextlib.redirect_stdout(io.StringIO()):
                    archive=package.main(['--platform',platform])
                with zipfile.ZipFile(archive) as z:
                    self.assertEqual(set(z.namelist()),{'switch/wrc4/wrc4.nro','switch/wrc4/README.txt','switch/wrc4/build-manifest.json'})
                    manifest=json.loads(z.read('switch/wrc4/build-manifest.json'))
                    self.assertEqual(manifest['renderer'],'D3D9 -> DXVK -> '+('OunceVK' if platform=='switch2' else 'NVK'))
                    self.assertEqual(manifest['game_assets'],'sdmc:/switch/wrc4/WRC 4')
                    self.assertEqual(manifest['data_directory'],'sdmc:/switch/wrc4')
                    self.assertFalse(manifest['game_data_included'])
                    self.assertFalse(manifest['hardware_tested'])
                    self.assertNotIn('v1.1',z.read('switch/wrc4/README.txt').decode())

    def test_media_overlay_notices_are_included_without_libraries(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);build=self.make_build(root)
            cache=build/'CMakeCache.txt'
            with cache.open('a') as out:
                for key,name in [('WRC4_FAUDIO_DIR','audio'),('WRC4_FFMPEG_DIR','video'),('WRC4_BOREALIS_LICENSE_DIR','ui')]:
                    prefix=root/name;(prefix/'share/licenses').mkdir(parents=True)
                    (prefix/'share/licenses/NOTICE').write_text(name+' public license')
                    (prefix/'lib').mkdir();(prefix/'lib/private.a').write_bytes(b'not a notice')
                    out.write(key+':PATH='+str(prefix)+'\n')
            with patch.object(package,'ROOT',root),contextlib.redirect_stdout(io.StringIO()):
                archive=package.main(['--platform','switch2'])
            with zipfile.ZipFile(archive) as z:
                self.assertEqual(z.read('switch/wrc4/licenses/faudio/NOTICE'),b'audio public license')
                self.assertEqual(z.read('switch/wrc4/licenses/ffmpeg/NOTICE'),b'video public license')
                self.assertEqual(z.read('switch/wrc4/licenses/borealis/NOTICE'),b'ui public license')
                self.assertFalse(any(name.endswith('.a') for name in z.namelist()))

    def test_native_diagnostics_have_distinct_names_and_no_game_requirement(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for platform in ['switch','switch2']:
                self.make_build(root,platform)
                with patch.object(package,'ROOT',root),contextlib.redirect_stdout(io.StringIO()):
                    archive=package.main(['--platform',platform,'--probe'])
                with zipfile.ZipFile(archive) as z:
                    self.assertIn('switch/wrc4/wrc4-'+platform+'-gpu-test.nro',z.namelist())
                    self.assertNotIn('switch/wrc4/wrc4.nro',z.namelist())
                    manifest=json.loads(z.read('switch/wrc4/build-manifest.json'))
                    self.assertEqual(manifest['mode'],'graphics diagnostic')
                    self.assertTrue(manifest['renderer'].startswith('D3D11 ->'))
                    self.assertIsNone(manifest['game_assets'])

    def test_sdk_license_allowlist_does_not_copy_sdk_binaries_or_game_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);self.make_build(root)
            sdk=root/'sdk';license_file=sdk/'libounce/licenses/COPYING';license_file.parent.mkdir(parents=True)
            license_file.write_text('SDK license notice')
            (sdk/'libounce/sdk-binary.bin').write_bytes(b'library binary')
            game=root/'WRC 4';game.mkdir();(game/'WRC4.exe').write_bytes(b'MZgame')
            db=root/'third_party/SDL_GameControllerDB/gamecontrollerdb.txt';db.parent.mkdir(parents=True)
            db.write_text('controller mapping');(db.parent/'LICENSE').write_text('mapping license')
            with patch.object(package,'ROOT',root),contextlib.redirect_stdout(io.StringIO()):
                archive=package.main(['--devkitpro',str(sdk)])
            with zipfile.ZipFile(archive) as z:
                names=z.namelist()
                self.assertIn('switch/wrc4/licenses/sdk/libounce/licenses/COPYING',names)
                self.assertIn('switch/wrc4/gamecontrollerdb.txt',names)
                self.assertFalse(any('sdk-binary' in n or 'WRC4.exe' in n for n in names))
            license_file.write_bytes(b'ELF\0binary')
            with patch.object(package,'ROOT',root):
                with self.assertRaisesRegex(SystemExit,'binary in a dependency license'):
                    package.main(['--devkitpro',str(sdk)])

    def test_inherited_cpu_archives_are_rejected_for_games(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);build=self.make_build(root)
            with (build/'CMakeCache.txt').open('a') as cache:
                cache.write('WRC4_SWITCH_GENERATED_ARCHIVE:FILEPATH=/old/game/lib_gen.a\n')
            with patch.object(package,'ROOT',root):
                with self.assertRaisesRegex(SystemExit,'experimental generated-code archives'):
                    package.main([])
                with contextlib.redirect_stdout(io.StringIO()):
                    archive=package.main(['--probe'])
            with zipfile.ZipFile(archive) as z:
                self.assertNotIn('cpu_variant',json.loads(z.read('switch/wrc4/build-manifest.json')))

    def test_wrong_toolchain_and_invalid_output_are_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);build=self.make_build(root)
            cache=build/'CMakeCache.txt';cache.write_text('CMAKE_TOOLCHAIN_FILE:FILEPATH=/sdk/cmake/Switch.cmake\n')
            with patch.object(package,'ROOT',root):
                with self.assertRaisesRegex(SystemExit,'Switch 2 toolchain'):package.main([])
                cache.write_text('CMAKE_TOOLCHAIN_FILE:FILEPATH=C:\\sdk\\libounce\\cmake\\Switch2.cmake\n')
                (build/'wrc4.nro').write_bytes(b'invalid')
                with self.assertRaisesRegex(SystemExit,'not an NRO'):package.main([])
                data=bytearray(128);data[16:20]=b'NRO0';data[24:28]=(1024).to_bytes(4,'little')
                (build/'wrc4.nro').write_bytes(data)
                with self.assertRaisesRegex(SystemExit,'truncated NRO extent'):package.main([])

if __name__=='__main__':unittest.main()
