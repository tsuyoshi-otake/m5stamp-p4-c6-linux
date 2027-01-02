#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Limited bFLT packer for these disposable guest binaries only.

Inputs are fully linked RV32IMAC medany objects with retained relocations,
one GOT entry for main and no libraries. Buildroot uses its own elf2flt.
"""
from pathlib import Path
import struct
import sys
from elftools.elf.elffile import ELFFile


def check(valid):
    if not valid:
        raise ValueError("unsupported ELF layout or relocation")


def pack(source):
    elf = ELFFile(source)
    check(elf.elfclass == 32 and elf.little_endian and elf.header.e_machine == 'EM_RISCV')
    text = elf.get_section_by_name('.text').data()
    data = elf.get_section_by_name('.data').data()
    bss = elf.get_section_by_name('.bss')
    check(elf.header.e_entry == 4 and not len(text) % 32)
    check(elf.get_section_by_name('.data')['sh_addr'] == len(text))
    check(not bss or bss['sh_addr'] == len(text) + len(data))
    check(data[:12] == b'\xff' * 4 + bytes(8) and data[16:20] == b'\xff' * 4)
    relocations = elf.get_section_by_name('.rela.data')
    fixes = []
    for rel in relocations.iter_relocations() if relocations else ():
        # ADD32/SUB32 pairs represent already resolved relative jump tables.
        check(rel['r_info_type'] in (1, 35, 39))
        if rel['r_info_type'] == 1:  # R_RISCV_32, absolute data pointer
            offset = rel['r_offset']
            check(not offset % 4 and len(text) + 20 <= offset < len(text) + len(data))
            fixes.append(struct.pack('>I', offset))
    end = 64 + len(text) + len(data)
    header = struct.pack('>4s15I', b'bFLT', 4, 68, 64 + len(text), end,
                         end + (bss['sh_size'] if bss else 0), 16384, end,
                         len(fixes), 3, 0, 0, 0, 0, 0, 0)
    return header + text + data + b''.join(fixes)


if __name__ == '__main__':
    out = Path(sys.argv[2])
    with open(sys.argv[1], 'rb') as src:
        out.write_bytes(pack(src))
    out.chmod(0o755)
