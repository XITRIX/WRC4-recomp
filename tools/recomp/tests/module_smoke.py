#!/usr/bin/env python3
"""Exercise the real PE loader/lifter with synthetic, redistributable inputs.

Usage: python3 tools/recomp/tests/module_smoke.py build/host/tools/recomp/recomp
No game executable/data is read or embedded in these tests.
"""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def pe_fixture():
    image = bytearray(0x1200)
    base = 0x400000
    def u16(at, value):
        struct.pack_into('<H', image, at, value)
    def u32(at, value):
        struct.pack_into('<I', image, at, value)
    def put(rva, data):
        at = rva - 0x1000 + 0x200
        image[at:at + len(data)] = data
    def r32(rva, value):
        put(rva, struct.pack('<I', value))
    u16(0, 0x5A4D); u32(0x3C, 0x80)
    image[0x80:0x84] = b'PE\0\0'
    u16(0x84, 0x14C); u16(0x86, 2); u16(0x94, 0xE0)
    u16(0x96, 0x0102)
    opt = 0x98
    u16(opt, 0x10B); u32(opt + 16, 0x1000); u32(opt + 28, base)
    u32(opt + 32, 0x1000); u32(opt + 36, 0x200)
    u32(opt + 56, 0x2000); u32(opt + 60, 0x200); u32(opt + 92, 16)
    for index, rva, size in [(0, 0x1300, 0x100), (1, 0x1200, 40), (5, 0x1400, 24), (9, 0x1500, 24)]:
        u32(opt + 96 + index * 8, rva); u32(opt + 100 + index * 8, size)
    sec = opt + 0xE0
    image[sec:sec + 8] = b'.text\0\0\0'
    for at, val in [(8, 0x800), (12, 0x1000), (16, 0x800), (20, 0x200), (36, 0x60000020)]:
        u32(sec + at, val)
    sec += 40
    image[sec:sec + 8] = b'.data\0\0\0'
    for at, val in [(8, 0x800), (12, 0x1800), (16, 0x800), (20, 0xA00), (36, 0xC0000040)]:
        u32(sec + at, val)
    # Two callers: call [IAT]; ret and a tail jmp [IAT]. Both must consult the IAT.
    put(0x1000, b'\xff\x15' + struct.pack('<I', base + 0x1280) + b'\xc3')
    put(0x1050, b'\xb8\x2a\0\0\0\xc3')
    put(0x1070, b'\xff\x25' + struct.pack('<I', base + 0x1280))
    # Name import from another guest module.
    for off, value in [(0, 0x1270), (12, 0x1260), (16, 0x1280)]:
        r32(0x1200 + off, value)
    put(0x1260, b'answer.dll\0'); r32(0x1270, 0x1290); r32(0x1280, 0x1290)
    put(0x1290, b'\0\0GetAnswer\0')
    # Exported code plus ordinal-only exported data.
    for off, value in [(16, 1), (20, 3), (24, 2), (28, 0x1340), (32, 0x1360), (36, 0x1370)]:
        r32(0x1300 + off, value)
    for i, value in enumerate((0x1050, 0x1070, 0x1F00)):
        r32(0x1340 + i * 4, value)
    r32(0x1360, 0x1380); r32(0x1364, 0x1390)
    put(0x1370, struct.pack('<HH', 0, 1)); put(0x1380, b'GetAnswer\0'); put(0x1390, b'TailCall\0')
    # Absolute code operands, four TLS fields, and a callback pointer are relocated.
    offsets = (0x002, 0x072, 0x500, 0x504, 0x508, 0x50C, 0xF20, 0xF24)
    r32(0x1400, 0x1000); r32(0x1404, 24)
    put(0x1408, b''.join(struct.pack('<H', 0x3000 | x) for x in offsets))
    for off, value in [(0, base + 0x1F00), (4, base + 0x1F04), (8, base + 0x1F10), (12, base + 0x1F20)]:
        r32(0x1500 + off, value)
    r32(0x1F00, 123); r32(0x1F20, base + 0x1050)
    # A zero ABSOLUTE entry is the padding relocation, not a relocated null callback.
    put(0x1416, b'\0\0')
    return image


def run(*args, ok=True):
    proc = subprocess.run(args, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if ok and proc.returncode:
        raise AssertionError(f'{args}: {proc.returncode}\n{proc.stdout}\n{proc.stderr}')
    if not ok and not proc.returncode:
        raise AssertionError(f'{args}: malformed input unexpectedly accepted')
    return proc


def main():
    recomp = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-module-smoke-') as directory:
        temp = Path(directory)
        fixture = temp / 'fixture.dll'
        data = pe_fixture()
        fixture.write_bytes(data)
        out = temp / 'generated'
        run(recomp, 'lift', str(fixture), '--out', str(out), '--module', 'fixture', '--image-base', '0x600000')
        manifest = json.loads((out / 'module.json').read_text())
        assert manifest['module'] == 'fixture'
        assert manifest['image_base'] == 0x600000
        assert manifest['entry'] == 0x601000
        assert manifest['export_count'] == 3
        assert manifest['import_count'] == 1
        sources = [(out / x) for x in (out / 'sources.txt').read_text().splitlines()]
        generated = '\n'.join(p.read_text() for p in sources)
        assert 'fixture_recomp_fn_table' in generated
        assert 'fixture_recomp_export_table' in generated
        assert 'recomp_call(c, rd32(0x601280u))' in generated
        assert '.tls_callbacks = 0x00601F20u' in generated
        exports = (out / 'src/exports.c').read_text()
        assert '{"", 3, 0x00601F00u}' in exports
        harness = temp / 'harness.c'
        harness.write_text('''#include <assert.h>
#include <stdlib.h>
#include "recomp/runtime.h"
uint8_t* recomp_mem;
void f_00601000(X86* c); void f_00601050(X86* c); void f_00601070(X86* c);
static int calls;
void recomp_call(X86* c, uint32_t target) { assert(target == 0x601050); ++calls; f_00601050(c); }
void recomp_unimpl(X86* c, uint32_t a, const char* w) { abort(); }
void recomp_trap(X86* c, uint32_t a, const char* w) { abort(); }
void recomp_missing_import(X86* c, const char* dll, const char* name, uint16_t ord) { abort(); }
int main(void) {
    recomp_mem = calloc(1, 8u << 20); assert(recomp_mem);
    /* The loader binds this IAT slot to a guest export, not a host shim. */
    wr32(0x601280, 0x601050);
    X86 c = {0}; c.esp = 0x700000; push32(&c, 0xDEADBEEF);
    f_00601000(&c); assert(c.eax == 42 && c.esp == 0x700000 && calls == 1);
    c.eax = 0; push32(&c, 0xDEADBEEF);
    f_00601070(&c); assert(c.eax == 42 && c.esp == 0x700000 && calls == 2);
    free(recomp_mem); return 0;
}
''')
        compiler = shutil.which('clang') or shutil.which('cc')
        assert compiler, 'a C compiler is required'
        exe = temp / 'smoke'
        run(compiler, '-std=c11', '-I', str(ROOT / 'runtime/include'), str(harness), *map(str, sources), '-o', str(exe))
        run(str(exe))
        # Negative checks: truncated sections, invalid export ordinal, missing relocs,
        # malformed relocation block, forwarded export, invalid module identifier.
        for label, mutate in [
            ('truncated', lambda b: b.__delitem__(slice(0x700, None))),
            ('export-ordinal', lambda b: struct.pack_into('<H', b, 0x570, 99)),
            ('no-relocations', lambda b: struct.pack_into('<II', b, 0x98 + 96 + 5 * 8, 0, 0)),
            ('relocation-block', lambda b: struct.pack_into('<I', b, 0x604, 0xFFFFFFF0)),
            ('forwarder', lambda b: struct.pack_into('<I', b, 0x540, 0x1380)),
        ]:
            changed = bytearray(data); mutate(changed)
            bad = temp / (label + '.dll'); bad.write_bytes(changed)
            run(recomp, 'analyze', str(bad), '--out', str(temp / label), '--image-base', '0x600000', ok=False)
        run(recomp, 'lift', str(fixture), '--module', 'invalid-name', ok=False)
        print('PE32 module smoke: exports, rebase, TLS metadata, imported call/tailcall execution, malformed inputs passed')


if __name__ == '__main__':
    main()
