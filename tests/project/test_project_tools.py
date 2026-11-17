"""Regression tests for corrupt-PE handling and staged game-file exclusion."""
import importlib.util
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / "tools/project" / (name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


inventory = load("inventory_game")
audit_repo = load("audit_repo")


def pe_fixture():
    data = bytearray(0x600)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HH", data, 0x84, 0x14C, 1)
    struct.pack_into("<HH", data, 0x94, 224, 0x2102)
    opt = 0x98
    struct.pack_into("<H", data, opt, 0x10B)
    struct.pack_into("<I", data, opt + 16, 0x1000)
    struct.pack_into("<I", data, opt + 28, 0x10000000)
    struct.pack_into("<II", data, opt + 56, 0x2000, 0x200)
    struct.pack_into("<I", data, opt + 92, 16)
    section = opt + 224
    data[section:section + 8] = b".rdata\0\0"
    struct.pack_into("<IIII", data, section + 8, 0x400, 0x1000, 0x400, 0x200)
    struct.pack_into("<I", data, section + 36, 0x40000040)
    return data


def put(data, rva, value):
    pos = rva - 0x1000 + 0x200
    data[pos:pos + len(value)] = value


class PEInventoryTests(unittest.TestCase):
    def test_named_ordinal_and_forwarded_exports(self):
        data = pe_fixture()
        struct.pack_into("<II", data, 0x98 + 96, 0x1100, 0x100)
        put(data, 0x1100, struct.pack("<IIHHIIIIIII", 0, 0, 0, 0, 0, 7, 3, 1,
                                     0x1140, 0x1150, 0x1158))
        put(data, 0x1140, struct.pack("<III", 0x1000, 0x1010, 0x1180))
        put(data, 0x1150, struct.pack("<I", 0x1170))
        put(data, 0x1158, struct.pack("<H", 0))
        put(data, 0x1170, b"Start\0")
        put(data, 0x1180, b"OTHER.Forwarded\0")
        exports = inventory.PE32(bytes(data)).exports()
        self.assertEqual(exports, [
            {"ordinal": 7, "names": ["Start"], "address": 0x10001000, "forwarder": None},
            {"ordinal": 8, "names": [], "address": 0x10001010, "forwarder": None},
            {"ordinal": 9, "names": [], "address": None, "forwarder": "OTHER.Forwarded"},
        ])

    def test_unbacked_rva_does_not_read_adjacent_file_bytes(self):
        pe = inventory.PE32(bytes(pe_fixture()))
        with self.assertRaises(inventory.PEError):
            pe.offset(0x1400)

    def test_truncated_optional_header_and_large_directory_count(self):
        data = pe_fixture()
        with self.assertRaises(inventory.PEError):
            inventory.PE32(bytes(data[:0x100]))
        struct.pack_into("<I", data, 0x98 + 92, 17)
        with self.assertRaises(inventory.PEError):
            inventory.PE32(bytes(data))

    def test_export_ordinal_out_of_range(self):
        data = pe_fixture()
        struct.pack_into("<II", data, 0x98 + 96, 0x1100, 0x100)
        put(data, 0x1100, struct.pack("<IIHHIIIIIII", 0, 0, 0, 0, 0, 1, 1, 1,
                                     0x1140, 0x1150, 0x1158))
        put(data, 0x1158, struct.pack("<H", 2))
        with self.assertRaises(inventory.PEError):
            inventory.PE32(bytes(data)).exports()

    def test_import_iat_addresses_and_ordinal_imports(self):
        data = pe_fixture()
        struct.pack_into("<II", data, 0x98 + 104, 0x1100, 40)
        put(data, 0x1100, struct.pack("<IIIII", 0x1140, 0, 0, 0x1180, 0x1160))
        put(data, 0x1140, struct.pack("<III", 0x1190, 0x80000025, 0))
        put(data, 0x1180, b"Engine.dll\0")
        put(data, 0x1190, b"\0\0Start\0")
        self.assertEqual(inventory.PE32(bytes(data)).imports(), [{
            "dll": "Engine.dll", "functions": [
                {"name": "Start", "ordinal": None, "iat": 0x10001160},
                {"name": None, "ordinal": 0x25, "iat": 0x10001164},
            ]}])

    def test_unterminated_import_directory_rejected(self):
        data = pe_fixture()
        struct.pack_into("<II", data, 0x98 + 104, 0x1100, 20)
        put(data, 0x1100, struct.pack("<IIIII", 0x1140, 0, 0, 0x1180, 0x1160))
        put(data, 0x1180, b"Engine.dll\0")
        with self.assertRaises(inventory.PEError):
            inventory.PE32(bytes(data)).imports()


class GameAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="wrc4-audit-")
        self.repo = Path(self.temp.name)
        self.run_git("init", "--quiet")
        self.game = self.repo / "WRC 4"
        self.game.mkdir()

    def tearDown(self):
        self.temp.cleanup()

    def run_git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.repo), *args], stderr=subprocess.PIPE)

    def stage(self, name, data):
        file = self.repo / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
        self.run_git("add", "--", name)

    def reasons(self):
        return [reason for _, reason in audit_repo.audit(self.repo, self.game)]

    def test_clean_source_allowed(self):
        self.stage("src/main.cpp", b"int main() { return 0; }\n")
        self.assertEqual(self.reasons(), [])

    def test_renamed_original_asset_rejected(self):
        (self.game / "data.mix").write_bytes(b"proprietary archive content")
        self.stage("docs/innocent.txt", b"proprietary archive content")
        self.assertIn("exact content of an installed game file", self.reasons())

    def test_checks_staged_bytes_even_when_worktree_replaced(self):
        self.stage("docs/innocent.txt", b"MZsynthetic executable")
        (self.repo / "docs/innocent.txt").write_text("clean replacement\n")
        self.assertIn("executable or Bink binary signature", self.reasons())

    def test_case_insensitive_game_extensions(self):
        self.stage("data/archive.MiX", b"renamed test fixture")
        self.assertIn("proprietary asset or compiled binary extension", self.reasons())

    def test_game_and_generated_directories_rejected(self):
        self.stage("WRC 4/Readme.txt", b"proprietary instructions")
        self.stage("generated/src/lifted.c", b"void game() {}")
        violations = audit_repo.audit(self.repo, self.game)
        self.assertTrue(any(name == "WRC 4/Readme.txt" for name, _ in violations))
        self.assertTrue(any(name == "generated/src/lifted.c" for name, _ in violations))

    def test_game_gitlink_rejected_and_source_gitlink_allowed(self):
        oid = "1234567890abcdef1234567890abcdef12345678"
        self.run_git("update-index", "--add", "--cacheinfo", "160000", oid, "third_party/dependency")
        self.assertEqual(self.reasons(), [])
        self.run_git("update-index", "--add", "--cacheinfo", "160000", oid, "WRC 4")
        self.assertIn("game installation or local build/output path", self.reasons())


if __name__ == "__main__":
    unittest.main()
