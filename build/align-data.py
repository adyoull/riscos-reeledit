#!/usr/bin/env python3
# align-data.py OBJECT.o...: give 4-byte alignment to every writable data
# section of 4 bytes or more that has less, in 32-bit little-endian ELF
# objects. Only the section header's sh_addralign changes (one byte): the
# contents and offsets don't, so it's what `.balign 4` straight after the
# assembler's `.data` gives, and what riscos-crossdev 1.13 does to UnixLib
# when it builds its toolchain.
#
# Why: a word load from data at an odd address aborts on a Pi (alignment
# exceptions are on), and an object whose .data has alignment 1 can land at
# any address. riscos-unixlib 5.0.3.10 and 5.0.3.11's libunixlib.a have four
# such objects (_exist.o, _riscosify.o, _profile.o, _signal.o; fixed in
# 5.0.3.12); build/use-unixlib.sh runs this on any release as a guard.
# Part of riscos-reeledit. GPL version 2 or later.
import struct
import sys

SHT_PROGBITS, SHT_NOBITS, SHF_WRITE = 1, 8, 1

for path in sys.argv[1:]:
    b = bytearray(open(path, 'rb').read())
    if b[:4] != b'\x7fELF' or b[4] != 1 or b[5] != 1:
        sys.exit(f'{path}: not a 32-bit little-endian ELF object')
    shoff, = struct.unpack_from('<I', b, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 0x2E)

    def header(i):
        return struct.unpack_from('<10I', b, shoff + i * shentsize)

    strings = header(shstrndx)[4]
    changed = []
    for i in range(shnum):
        name, typ, flags, _, _, size, _, _, align, _ = header(i)
        if typ in (SHT_PROGBITS, SHT_NOBITS) and flags & SHF_WRITE and size >= 4 and align < 4:
            struct.pack_into('<I', b, shoff + i * shentsize + 32, 4)
            end = b.index(0, strings + name)
            changed.append(f'{b[strings + name:end].decode()} ({size} bytes) aligned {align} -> 4')
    if changed:
        open(path, 'wb').write(b)
        print(f'{path}: ' + ', '.join(changed))
