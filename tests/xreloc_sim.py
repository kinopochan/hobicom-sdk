#!/usr/bin/env python3
"""xreloc_sim.py -- .X の置き直し (hobicom-os の mkx.py --relocatable とローダー) を .SYS で真似る

  xreloc_sim.py prog0.elf OUT.SYS [--base 0x20000000]

prog0.elf は番地 0 でリンクし、--emit-relocs を付けた物。mkx.py と同じく、載せる節 (SHF_ALLOC) への
R_SH_DIR32 だけを拾い、objcopy -O binary した中身の各語に base を足して OUT.SYS に書く。
これが起動ロム (0x2000_0000 に読んで jmp) で動けば、.X でも同じ置き直しで動く見込み。

ほかの種類の置き直しは数だけ出す (pc 相対の物はリンクの時に解けているので要らない)。
mkx.py は R_SH_DIR32 以外を黙って捨てるので、絶対番地の種類が他に出たら知らせる。
pyelftools が要る (mkx.py と同じ)。docs/cxx.md の「.X で例外を使う」
"""
import argparse
import collections
import struct
import subprocess
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile

R_SH_DIR32 = 1
# pc 相対など、リンクの時に解けていて置き直しの要らない物 (binutils include/elf/sh.h)
R_SH_PCREL = {2: 'REL32', 3: 'DIR8WPN', 4: 'IND12W', 5: 'DIR8WPL', 6: 'DIR8WPZ', 7: 'DIR8BP', 8: 'DIR8W',
              9: 'DIR8L', 0: 'NONE', 25: 'SWITCH16', 26: 'SWITCH32', 27: 'USES', 28: 'COUNT', 29: 'ALIGN',
              30: 'CODE', 31: 'DATA', 32: 'LABEL', 33: 'SWITCH8'}


def main():
    p = argparse.ArgumentParser()
    p.add_argument('elf')
    p.add_argument('out')
    p.add_argument('--base', type=lambda v: int(v, 0), default=0x20000000)
    p.add_argument('--objcopy', default='sh-elf-objcopy')
    a = p.parse_args()

    relocs = set()
    kinds = collections.Counter()
    bad = collections.Counter()
    with open(a.elf, 'rb') as f:
        elf = ELFFile(f)
        for sec in elf.iter_sections():
            if sec.header['sh_type'] not in ('SHT_RELA', 'SHT_REL'):
                continue
            tgt = elf.get_section(sec.header['sh_info'])
            if not (tgt.header['sh_flags'] & 0x2):
                continue
            for r in sec.iter_relocations():
                t = r['r_info_type']
                if t == R_SH_DIR32:
                    relocs.add(r['r_offset'])
                    kinds[(tgt.name, 'DIR32')] += 1
                elif t in R_SH_PCREL:
                    kinds[(tgt.name, R_SH_PCREL[t])] += 1
                else:
                    bad[(tgt.name, t)] += 1

    tmp = Path(a.out + '.body')
    subprocess.run([a.objcopy, '-O', 'binary', a.elf, str(tmp)], check=True)
    body = bytearray(tmp.read_bytes())
    tmp.unlink()
    for off in sorted(relocs):
        if off + 4 > len(body):
            print(f'xreloc_sim: 置き直しの位置 0x{off:X} が中身 ({len(body)} B) の外', file=sys.stderr)
            sys.exit(1)
        v, = struct.unpack_from('>I', body, off)
        struct.pack_into('>I', body, off, (v + a.base) & 0xFFFFFFFF)
    Path(a.out).write_bytes(body)

    for (sec, k), n in sorted(kinds.items()):
        if sec in ('.eh_frame', '.gcc_except_table') or k == 'DIR32':
            print(f'  {sec:20s} {k:8s} {n}')
    print(f'xreloc_sim: {a.out} {len(body)} B、DIR32 {len(relocs)} か所を +0x{a.base:08X}')
    if bad:
        for (sec, t), n in sorted(bad.items()):
            print(f'xreloc_sim: mkx.py が捨てる種類の置き直し: {sec} type {t} × {n}', file=sys.stderr)
        sys.exit(1)


if __name__ == '__main__':
    main()
