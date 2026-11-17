#!/usr/bin/env python3
"""Synthetic cached C/report metadata census; read-only and sparse-owner safety."""
from pathlib import Path
import hashlib
import json
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from census_guarded_switches import census


def main():
    with tempfile.TemporaryDirectory(prefix='wrc4-switch-census-') as temporary:
        root=Path(temporary);cached=root/'cached';source=cached/'src';source.mkdir(parents=True);report=root/'report';report.mkdir()
        table=source/'table.c';table.write_text(''.join(f'{{0x{a:08X}u, f_{a:08X}}},\n' for a in (0x401100,0x401200,0x401300,0x401400)))
        (source/'gen_0000.c').write_text('void f_00401100(X86* c) {\n/* 0040110A: jmp [eax 4+0x401800] */\n}\nvoid f_00401200(X86* c) {\n/* 0040120B: jmp [ecx 4+0x401900] */\n}\n')
        (source/'gen_0001.c').write_text('void f_00401300(X86* c) {\n/* 00401301: jmp eax */\n}\nvoid f_00401400(X86* c) {\n/* 00401402: jmp [edx 4+0x401A00] */\n}\n')
        (report/'functions.csv').write_text('start,insns\n0x00401100,20\n0x00401150,30\n0x00401200,40\n0x00401300,50\n')
        (report/'switches.csv').write_text('owner,dispatch,table,cases\n0x00401100,0x0040110A,0x00401800,8\n0x00401150,0x0040110A,0x00401800,8\n0x00401200,0x0040120B,0x00401900,4\n0x00401300,0x0040110A,0x00401800,8\n')
        regions=root/'replacements.json';regions.write_text(json.dumps({'functions':[{'start':'0x401200','end':'0x401280'}]}))
        before={p:hashlib.sha256(p.read_bytes()).digest() for p in root.rglob('*') if p.is_file()}
        result=census(cached,report,regions)
        assert result['cached_indexed_dispatches']==3 and result['matched_dispatches']==2
        assert result['selected_functions']==2 and result['selected_instructions']==70
        assert result['affected_chunks']==2 and result['affected_chunk_definitions']==4
        assert result['owners_absent_cached_base']==['00401150'] and result['owners_inside_manual_regions']==1
        assert result['unmatched_dispatches']==['00401402']
        assert [r['address'] for r in result['owners']]==['00401100','00401300']
        for path,digest in before.items():assert hashlib.sha256(path.read_bytes()).digest()==digest
        command=[sys.executable,str(ROOT/'tools/census_guarded_switches.py'),'--cached',str(cached),'--report',str(report),'--replacements',str(regions),'--out',str(root/'out/census.json'),'--entries-out',str(root/'out/entries.txt')]
        subprocess.run(command,check=True,capture_output=True)
        assert json.loads((root/'out/census.json').read_text())==result
        assert (root/'out/entries.txt').read_text().splitlines()[1:]==['00401100','00401300']
        table.write_text(table.read_text()+'{0x00401500u, f_00401500},\n')
        try:census(cached,report,regions)
        except ValueError as error:assert 'no body' in str(error)
        else:raise AssertionError('missing cached source accepted')
        print('PASS: read-only switch census, shared/sparse owners, manual-region exclusion, missing-base and unresolved-site inventory, reproducible emission file')
if __name__=='__main__':main()
