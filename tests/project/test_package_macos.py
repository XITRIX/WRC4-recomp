"""Local bundle allowlist tests, using synthetic Mach-O and game files only."""
import importlib.util
from pathlib import Path
import plistlib
import struct
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('package_macos', ROOT / 'tools/package_macos.py')
packager = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packager)


def macho(library=None):
    commands = b''
    if library:
        name = library.encode() + b'\0'
        commands = struct.pack('<6I', 0xC, 24 + len(name), 24, 0, 0, 0) + name
    return struct.pack('<8I', 0xFEEDFACF, 0x0100000C, 0, 2,
                       int(bool(commands)), len(commands), 0, 0) + commands


class MacOSPackageTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.build = self.root / 'build'
        self.build.mkdir()
        self.binary = self.build / 'native/wrc4'
        self.binary.parent.mkdir()
        self.binary.write_bytes(macho('/usr/lib/libSystem.B.dylib'))
        self.mappings = self.root / 'third_party/SDL_GameControllerDB/gamecontrollerdb.txt'
        self.mappings.parent.mkdir(parents=True)
        self.mappings.write_text('# synthetic public mapping fixture\n')
        self.output = self.build / 'WRC4.app'
        self.game = self.root / 'WRC 4'
        self.game.mkdir()
        for name in ('WRC4.exe', 'Engine.dll', 'wrc4.ico', 'DATA.MIX'):
            (self.game / name).write_bytes(b'synthetic proprietary fixture ' + name.encode())
        # Adjacent build files must never leak through a directory copy.
        (self.binary.parent / 'LauncherDialogDLL.dll').write_bytes(b'fixture DLL')
        (self.binary.parent / 'shader-cache.bin').write_bytes(b'fixture cache')

    def package(self, **kwargs):
        return packager.package(self.binary, self.output, root=self.root, **kwargs)

    def test_exact_allowlist_and_original_separation(self):
        before = {p.name: p.read_bytes() for p in self.game.iterdir()}
        self.assertEqual(self.package(), self.output)
        files = {str(p.relative_to(self.output)) for p in self.output.rglob('*') if p.is_file()}
        self.assertEqual(files, {'Contents/Info.plist', 'Contents/MacOS/wrc4',
                                 'Contents/Resources/gamecontrollerdb.txt'})
        executable = self.output / 'Contents/MacOS/wrc4'
        self.assertEqual(executable.read_bytes(), self.binary.read_bytes())
        self.assertTrue(executable.stat().st_mode & 0o111)
        info = plistlib.loads((self.output / 'Contents/Info.plist').read_bytes())
        self.assertEqual(info['CFBundleIdentifier'], 'com.daniilvinogradov.wrc4recomp')
        self.assertEqual(info['CFBundleDisplayName'], 'WRC4 Recompiled')
        self.assertEqual(info['CFBundlePackageType'], 'APPL')
        self.assertEqual(info['CFBundleExecutable'], 'wrc4')
        self.assertNotIn('LSUIElement', info)
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.game.iterdir()})
        # Repack rebuilds the allowlist instead of retaining stale resources.
        (self.output / 'Contents/Resources/stale.txt').write_text('stale')
        self.package()
        self.assertFalse((self.output / 'Contents/Resources/stale.txt').exists())
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.game.iterdir()})

    def test_reject_assets_and_external_libraries_before_replacing(self):
        self.package()
        before = (self.output / 'Contents/MacOS/wrc4').read_bytes()
        for invalid in (b'MZ' + bytes(128), bytes(32), macho('@rpath/private.dylib'),
                        macho('/private/tmp/library.dylib'), macho()[:20]):
            self.binary.write_bytes(invalid)
            with self.assertRaises(ValueError):
                self.package()
            self.assertEqual((self.output / 'Contents/MacOS/wrc4').read_bytes(), before)

    def test_reject_output_escape_and_symlink(self):
        for output in (self.game / 'WRC4.app', self.build / '../WRC 4/WRC4.app',
                       self.build / 'not-an-app'):
            with self.assertRaises(ValueError):
                packager.package(self.binary, output, root=self.root)
        link = self.build / 'redirect'
        link.symlink_to(self.game, target_is_directory=True)
        with self.assertRaises(ValueError):
            packager.package(self.binary, link / 'WRC4.app', root=self.root)
        self.output.symlink_to(self.game, target_is_directory=True)
        with self.assertRaises(ValueError):
            self.package()
        self.assertEqual(len(list(self.game.iterdir())), 4)

    def test_optional_signing_is_ad_hoc_without_entitlements(self):
        with patch.object(packager.subprocess, 'run') as run:
            self.package(sign=True)
        args = run.call_args.args[0]
        self.assertEqual(args[:4], ['codesign', '--force', '--sign', '-'])
        self.assertEqual(len(args), 5)
        self.assertTrue(run.call_args.kwargs['check'])


if __name__ == '__main__':
    unittest.main()
