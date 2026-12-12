#!/usr/bin/env python3
"""
RISC-V substitute for Arm GCC:
  -fpic -mpic-register=r9 -msingle-pic-base -mno-pic-data-is-text-relative

Arm keeps all PIC data via r9/GOT. RISC-V -fpic still emits PC-relative
accesses into the link-time RAM window (origin 0x80000000):
    auipc rd, 0x80000
    lw / lbu / sb / addi ...

Rewrite those into gp-relative forms. ZAYA sets thread gp to the relocated
GOT base (Arm r9). PC+0x80000000 faults after XIP remap.

RVC allows a 32-bit instruction on a 2-byte boundary; do not require pc % 4 == 0.
"""
from __future__ import annotations

import struct
import sys

AUIPC_OPCODE = 0x17
LOAD_OPCODE = 0x03
STORE_OPCODE = 0x23
OPIMM_OPCODE = 0x13
FUNCT3_ADDI = 0x0
NOP = 0x00000013
GP = 3
RAM_HI = 0x80000000


def decode_auipc(word: int):
    if (word & 0x7F) != AUIPC_OPCODE:
        return None
    rd = (word >> 7) & 0x1F
    imm = word & 0xFFFFF000
    return rd, imm


def decode_i_type(word: int, opcode: int):
    if (word & 0x7F) != opcode:
        return None
    rd = (word >> 7) & 0x1F
    funct3 = (word >> 12) & 0x7
    rs1 = (word >> 15) & 0x1F
    imm = (word >> 20) & 0xFFF
    if imm & 0x800:
        imm -= 0x1000
    return rd, funct3, rs1, imm


def decode_s_store(word: int):
    if (word & 0x7F) != STORE_OPCODE:
        return None
    funct3 = (word >> 12) & 0x7
    rs1 = (word >> 15) & 0x1F
    rs2 = (word >> 20) & 0x1F
    imm = ((word >> 7) & 0x1F) | (((word >> 25) & 0x7F) << 5)
    if imm & 0x800:
        imm -= 0x1000
    return funct3, rs1, rs2, imm


def gp_offset(target: int, got_addr: int) -> int:
    off = (target - got_addr) & 0xFFFFFFFF
    if off >= 0x80000000:
        off -= 0x100000000
    if off < -2048 or off > 2047:
        raise ValueError("gp offset %d out of range (target=0x%x got=0x%x)" % (off, target, got_addr))
    return off


def encode_load_gp(rd: int, funct3: int, imm: int) -> int:
    return ((imm & 0xFFF) << 20) | (GP << 15) | (funct3 << 12) | (rd << 7) | LOAD_OPCODE


def encode_store_gp(funct3: int, rs2: int, imm: int) -> int:
    imm12 = imm & 0xFFF
    return (
        (((imm12 >> 5) & 0x7F) << 25)
        | (rs2 << 20)
        | (GP << 15)
        | (funct3 << 12)
        | ((imm12 & 0x1F) << 7)
        | STORE_OPCODE
    )


def encode_addi_gp(rd: int, imm: int) -> int:
    return ((imm & 0xFFF) << 20) | (GP << 15) | (FUNCT3_ADDI << 12) | (rd << 7) | OPIMM_OPCODE


def gpify(path: str) -> int:
    with open(path, "rb") as f:
        data = bytearray(f.read())

    if data[:4] != b"\x7fELF" or data[4] != 1:
        print("emr_riscv_pie_gpify: need ELF32")
        return 1

    e_shoff = struct.unpack_from("<I", data, 32)[0]
    e_shentsize = struct.unpack_from("<H", data, 46)[0]
    e_shnum = struct.unpack_from("<H", data, 48)[0]
    e_shstrndx = struct.unpack_from("<H", data, 50)[0]

    def shdr(i: int) -> dict:
        off = e_shoff + i * e_shentsize
        return {
            "name_off": struct.unpack_from("<I", data, off + 0)[0],
            "type": struct.unpack_from("<I", data, off + 4)[0],
            "flags": struct.unpack_from("<I", data, off + 8)[0],
            "addr": struct.unpack_from("<I", data, off + 12)[0],
            "offset": struct.unpack_from("<I", data, off + 16)[0],
            "size": struct.unpack_from("<I", data, off + 20)[0],
        }

    str_sh = shdr(e_shstrndx)
    strtab = data[str_sh["offset"] : str_sh["offset"] + str_sh["size"]]

    def sec_name(sh: dict) -> str:
        n = sh["name_off"]
        end = strtab.index(b"\0", n)
        return strtab[n:end].decode("ascii", "replace")

    got_addr = None
    exec_secs = []
    for i in range(e_shnum):
        sh = shdr(i)
        n = sec_name(sh)
        if n == ".got":
            got_addr = sh["addr"]
        if sh["type"] == 1 and (sh["flags"] & 0x2) and sh["size"] >= 8:
            if n == ".got" or n.startswith(".data") or n.startswith(".rodata"):
                continue
            exec_secs.append(sh)

    if got_addr is None:
        print("emr_riscv_pie_gpify: .got not found")
        return 1

    patches = 0
    skipped = 0
    for sh in exec_secs:
        base = sh["offset"]
        size = sh["size"]
        addr = sh["addr"]
        i = 0
        while i + 8 <= size:
            file_off = base + i
            pc = addr + i
            w0 = struct.unpack_from("<I", data, file_off)[0]
            if (w0 & 0x3) != 0x3:
                i += 2
                continue
            au = decode_auipc(w0)
            if au is None:
                # 2-byte step: a 32-bit non-auipc window can hide a real
                # auipc that starts 2 bytes later (RVC-aligned PIC sequences).
                i += 2
                continue
            rd, imm_hi = au
            target_base = (pc + imm_hi) & 0xFFFFFFFF
            w1 = struct.unpack_from("<I", data, file_off + 4)[0]
            if (w1 & 0x3) != 0x3:
                i += 2
                continue
            ld = decode_i_type(w1, LOAD_OPCODE)
            st = decode_s_store(w1)
            addi = decode_i_type(w1, OPIMM_OPCODE)
            try:
                # Final address (auipc base + lo) must land in link RAM
                # 0x80000000+. auipc alone may be 0x7ffffxxxx just below that.
                if ld is not None and ld[2] == rd:
                    rd2, funct3, _rs1, lo = ld
                    final = (target_base + lo) & 0xFFFFFFFF
                    if (final & RAM_HI) == 0:
                        i += 2
                        continue
                    new_w1 = encode_load_gp(rd2, funct3, gp_offset(final, got_addr))
                elif st is not None and st[1] == rd:
                    funct3, _rs1, rs2, lo = st
                    final = (target_base + lo) & 0xFFFFFFFF
                    if (final & RAM_HI) == 0:
                        i += 2
                        continue
                    new_w1 = encode_store_gp(funct3, rs2, gp_offset(final, got_addr))
                elif addi is not None and addi[1] == FUNCT3_ADDI and addi[2] == rd:
                    rd2, _f3, _rs1, lo = addi
                    final = (target_base + lo) & 0xFFFFFFFF
                    if (final & RAM_HI) == 0:
                        i += 2
                        continue
                    new_w1 = encode_addi_gp(rd2, gp_offset(final, got_addr))
                else:
                    i += 2
                    continue
            except ValueError as exc:
                print("emr_riscv_pie_gpify: skip 0x%x: %s" % (pc, exc))
                skipped += 1
                i += 2
                continue

            struct.pack_into("<I", data, file_off, NOP)
            struct.pack_into("<I", data, file_off + 4, new_w1)
            patches += 1
            i += 8

    with open(path, "wb") as out:
        out.write(data)
    print(
        "emr_riscv_pie_gpify: %s patched %d pair(s), skipped %d (got=0x%x)"
        % (path, patches, skipped, got_addr)
    )
    return 1 if skipped else 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: emr_riscv_pie_gpify.py <elf>")
        sys.exit(2)
    sys.exit(gpify(sys.argv[1]))
