"""Pinned public-source patch seam, idempotence and fail-closed checks; no SDK."""
import hashlib
import io
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
import urllib.request

ROOT=Path(__file__).resolve().parents[2]
COMMIT='0c423758079863fc3044ba26dd00fc89c41f469e'
SHA256='1fc6b6827a5c5cc4050136dcccd45ec2e3f3695de1704553cef3178082fcc4d1'
FETCH='--fetch' in sys.argv
if FETCH:sys.argv.remove('--fetch')

class FAudioPatchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cached=ROOT/f'build/deps/src/faudio-{COMMIT}.tar.gz'
        cls.archive=cached.read_bytes() if cached.is_file() else None
        if cls.archive is None and FETCH:
            with urllib.request.urlopen(f'https://codeload.github.com/FNA-XNA/FAudio/tar.gz/{COMMIT}',timeout=60) as stream:cls.archive=stream.read()
        if cls.archive is not None and hashlib.sha256(cls.archive).hexdigest()!=SHA256:raise AssertionError('Pinned FAudio archive hash mismatch')

    def pristine(self,path):
        if self.archive is None:self.skipTest('Pinned FAudio archive unavailable offline; CI runs this script with --fetch')
        source=path/'src';source.mkdir()
        with tarfile.open(fileobj=io.BytesIO(self.archive),mode='r:gz') as archive:
            for name in ('FACT.c','FACT_internal.c','FACT_internal.h'):
                file=archive.extractfile(f'FAudio-{COMMIT}/src/{name}')
                self.assertIsNotNone(file);(source/name).write_bytes(file.read())
        return source

    def patch(self,path):
        return subprocess.run([sys.executable,str(ROOT/'third_party/faudio/patch_fact_routing.py'),str(path)],text=True,capture_output=True)

    def test_pinned_seams_and_repeat_application(self):
        with tempfile.TemporaryDirectory(prefix='wrc4-faudio-patch-') as folder:
            path=Path(folder);source=self.pristine(path);result=self.patch(path)
            self.assertEqual(result.returncode,0,result.stderr)
            before={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir()}
            self.assertIn('FACT_routing.c',before)
            self.assertIn('routingApplied', (source/'FACT.c').read_text())
            result=self.patch(path);self.assertEqual(result.returncode,0,result.stderr)
            self.assertEqual(before,{p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in source.iterdir()})

    def test_unknown_source_layout_is_rejected(self):
        with tempfile.TemporaryDirectory(prefix='wrc4-faudio-reject-') as folder:
            path=Path(folder);source=self.pristine(path);header=source/'FACT_internal.h'
            header.write_text(header.read_text().replace('/* Internal functions */','/* changed upstream layout */'))
            result=self.patch(path);self.assertNotEqual(result.returncode,0);self.assertIn('seam mismatch',result.stderr)
            self.assertFalse((source/'FACT_routing.c').exists())

if __name__=='__main__':unittest.main()
