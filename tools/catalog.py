#!/usr/bin/env python3
"""The function catalog for nocturne.exe, with pcrecomp's own tools (no IDA).

Seeds first (work/nocturne.seeds.json), then pcrecomp's disasm/disasm32.py.
Watcom C++ has no MSVC RTTI, so rtti.py has nothing to give; two Watcom
habits hide entries from a recursive descent instead, and are seeded here:

  * the static-initializer table: 6-byte records {type, priority, fn} that
    the CRT's __InitRtns walks through a pointer (the longest run of such
    records in DGROUP: 169 of them, at 0x005C1012 in v1.0). The ~90 C++
    static constructors (class registrations among them) live only there.
  * a code address handed over as `push imm32` / `mov reg, imm32` (a class
    factory passed to its registration call: CWerewolf's at 0x00555A60), or
    stored as data in DGROUP (callback tables), that no call names.

About five minutes; skipped when the catalog exists (--force redoes it).

    py -3 tools/catalog.py
Output: work/nocturne.seeds.json, work/nocturne.functions.json, log in work/nocturne.catalog.log
"""
import json
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCR = os.environ.get('PCRECOMP', os.path.join(ROOT, '..', 'pcrecomp'))
WORK = os.path.join(ROOT, 'work')
EXE = os.path.join(ROOT, 'game', 'nocturne.exe')

# Watcom's alignment fill (lea eax,[eax+0] and friends), and what may open a function.
PAD = (b'\x8d\x80\x00\x00\x00\x00', b'\x8d\x92\x00\x00\x00\x00', b'\x8d\x40\x00', b'\x8d\x52\x00',
       b'\x8b\xc0', b'\x89\xc9', b'\x8b\xdb', b'\x8b\xc9', b'\x8b\xd2', b'\x90', b'\xc3')
FIRST = {'push', 'mov', 'sub', 'xor', 'cmp', 'test', 'fld', 'fldz', 'fild', 'call', 'jmp',
         'lea', 'nop', 'and', 'or', 'ret', 'movzx', 'inc', 'dec'}
BAD = {'in', 'out', 'insb', 'insd', 'outsb', 'outsd', 'lcall', 'ljmp', 'retf', 'int', 'int3',
       'into', 'hlt', 'bound', 'arpl', 'aam', 'aad', 'aaa', 'aas', 'daa', 'das', 'salc', 'lahf',
       'sahf', 'sti', 'cli', 'popal', 'pushal', 'lodsb', 'lodsd', 'scasb', 'scasd', 'movsb',
       'movsd', 'cmpsb', 'cmpsd', 'stosb', 'stosd', 'loop', 'loope', 'loopne', 'jecxz', 'rcl', 'rcr'}


def sections(d):
    pe = struct.unpack_from('<I', d, 0x3C)[0]
    n, opt = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    base = struct.unpack_from('<I', d, pe + 0x34)[0]
    out = []
    for i in range(n):
        o = pe + 24 + opt + 40 * i
        vs, va, rs, ro, ch = struct.unpack_from('<IIII12xI', d, o + 8)
        out.append((d[o:o + 8].rstrip(b'\0').decode(), base + va, max(vs, rs) if ro else 0, ro, ch))
    return base, out


def seeds(d):
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    base, secs = sections(d)
    code = next(s for s in secs if s[4] & 0x20)          # AUTO: Watcom's code segment
    cs, ce = code[1], code[1] + code[2]
    at = lambda va, n: d[code[3] + va - cs: code[3] + va - cs + n]  # noqa: E731
    out = set()
    best = []
    for name, lo, size, ro, ch in secs:
        if name != 'DGROUP':
            continue
        o = ro
        while o < ro + size - 6:                         # the longest run of init records
            run, k = [], o
            while True:
                kind, _pri, fn = struct.unpack_from('<BBI', d, k)
                if kind > 2 or not cs <= fn < ce:
                    break
                run.append(fn)
                k += 6
            if len(run) > len(best):
                best, where = run, lo + o - ro
            o = k + 1 if run else o + 1
    out |= set(best)
    if best:
        print('init records: %d at 0x%08X' % (len(best), where))
    init = len(out)
    for name, lo, size, ro, ch in secs:
        if not ro or name in ('.reloc', '.rsrc', '.idata'):
            continue
        blob = d[ro:ro + size]
        for k in range(1, len(blob) - 3):
            t = struct.unpack_from('<I', blob, k)[0]
            if not cs + 8 <= t < ce or t in out:
                continue
            # In code, a dword into it is mostly a jump-table entry (Watcom keeps
            # those in AUTO): only an immediate of push / mov reg counts.
            if ch & 0x20 and not (blob[k - 1] == 0x68 or 0xB8 <= blob[k - 1] <= 0xBF):
                continue
            before = at(t - 8, 8)
            if not (any(before.endswith(p) for p in PAD) or before[-5] == 0xE9 or before[-2] == 0xEB):
                continue
            ins = list(md.disasm(at(t, 48), t))[:4]
            if len(ins) == 4 and ins[0].mnemonic in FIRST and not any(
                    i.mnemonic in BAD or 'add byte ptr [' in i.mnemonic + ' ' + i.op_str for i in ins):
                out.add(t)   # ponytail: heuristic; a false start costs one unused lifted body
    print('seeds: %d init records, %d code pointers' % (init, len(out) - init))
    return sorted(out)


def main():
    cat = os.path.join(WORK, 'nocturne.functions.json')
    if os.path.exists(cat) and '--force' not in sys.argv:
        print('catalog already there (--force redoes it)')
        return 0
    if not os.path.exists(EXE):
        print('no game/nocturne.exe: copy your own (tools/setup.ps1 does)')
        return 1
    os.makedirs(WORK, exist_ok=True)
    sp = os.path.join(WORK, 'nocturne.seeds.json')
    json.dump(seeds(open(EXE, 'rb').read()), open(sp, 'w'))
    with open(os.path.join(WORK, 'nocturne.catalog.log'), 'w') as log:
        cmd = [sys.executable, os.path.join(PCR, 'tools', 'disasm', 'disasm32.py'), EXE, '-o', cat,
               '--seed-functions', sp]
        if subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT).returncode:
            print('disasm32.py failed, see work/nocturne.catalog.log')
            return 1
    for line in open(os.path.join(WORK, 'nocturne.catalog.log')):
        if 'Functions:' in line or 'coverage' in line:
            print(line.strip())
    return 0


if __name__ == '__main__':
    sys.exit(main())
