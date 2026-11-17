#!/usr/bin/env python3
"""Bounded PE analysis regression for --no-reloc-entries.

The synthetic input contains entry/export/direct-call/TLS targets and an
uncalled relocation-only target, plus a relocation-backed jump table. No game
or original D3DCompiler module is analyzed by this test.
"""
import csv
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import module_smoke


def fixture():
    image = module_smoke.pe_fixture()
    base = 0x400000
    def put(rva,data):
        at=rva-0x1000+0x200
        image[at:at+len(data)]=data
    def u32(at,value):struct.pack_into('<I',image,at,value)
    def r32(rva,value):put(rva,struct.pack('<I',value))
    # Entry calls an ordinary helper and an import. Neither is a relocation seed.
    put(0x1000,b'\xe8'+struct.pack('<i',0x1080-0x1005)+b'\xff\x15'+struct.pack('<I',base+0x1280)+b'\xc3')
    for rva,value in [(0x1080,42),(0x10a0,43),(0x10c0,44),(0x1120,1),(0x1140,2)]:
        put(rva,b'\xb8'+struct.pack('<I',value)+b'\xc3')
    r32(0x1f20,base+0x10a0)  # Independent TLS callback, not an export/direct call.
    r32(0x1f40,base+0x10c0)  # Independent pointer to uncalled executable code.
    # Exported switch with two HIGHLOW relocation-backed case pointers.
    put(0x1100,b'\x83\xf8\x01\x77\x07\xff\x24\x85'+struct.pack('<I',base+0x1e00)+b'\xc3')
    r32(0x1e00,base+0x1120);r32(0x1e04,base+0x1140)
    # Preserve original exported code and ordinal-only data, adding the switch.
    r32(0x1300+20,4);r32(0x1300+24,3)
    for i,rva in enumerate((0x1050,0x1070,0x1f00,0x1100)):r32(0x1340+4*i,rva)
    r32(0x1368,0x13a0);put(0x1374,struct.pack('<H',3));put(0x13a0,b'Switch\0')
    relocations=(0x007,0x072,0x500,0x504,0x508,0x50c,0xf20,0xf40,0x108,0xe00,0xe04)
    r32(0x1404,32)
    put(0x1408,b''.join(struct.pack('<H',0x3000|x) for x in relocations)+b'\0\0')
    u32(0x98+100+5*8,32)
    return image


def analyze(recomp,pe,out,disabled):
    env=dict(os.environ,RECOMP_NO_GAPSCAN='1')
    args=[str(recomp),'analyze',str(pe),'--out',str(out)]
    if disabled:args+=['--no-reloc-entries']
    proc=subprocess.run(args,env=env,text=True,capture_output=True)
    if proc.returncode:raise AssertionError(f'{args}: {proc.returncode}\n{proc.stdout}\n{proc.stderr}')
    assert '11 relocations' in proc.stdout
    with (out/'functions.csv').open() as file:rows=list(csv.DictReader(file))
    entries={int(row['start'],16) for row in rows}
    report=(out/'analysis.md').read_text()
    assert re.search(r'\| Jump tables / entries \| 1 / 2 \|',report)
    # Exports, the process entry, a direct call target and TLS callback survive.
    required={0x401000,0x401050,0x401070,0x401080,0x4010a0,0x401100}
    assert required<=entries,(disabled,sorted(required-entries))
    assert (0x4010c0 in entries)==(not disabled),(disabled,sorted(entries))
    return entries


def main():
    recomp=Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix='wrc4-reloc-entries-') as directory:
        temp=Path(directory);pe=temp/'fixture.dll';pe.write_bytes(fixture())
        regular=analyze(recomp,pe,temp/'default',False)
        bounded=analyze(recomp,pe,temp/'bounded',True)
        assert bounded<regular
        print('Relocation entry smoke passed: default retained, optional entry suppression, exports/calls/TLS retained, relocation-backed jump table preserved')


if __name__=='__main__':main()
