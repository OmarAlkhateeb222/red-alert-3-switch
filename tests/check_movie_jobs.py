"""Run two private Switch builds on the same synthetic VP6 blocks (Unicorn, pyelftools)."""
from collections import Counter
from pathlib import Path
from random import Random
import argparse
import struct
import subprocess
import sys

from switch_build import root

sys.path.insert(0, str(root / "out/movie-test-deps"))
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_BLOCK
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP

BASE = 0x100000000
CTX = 0x05000000
STOP = 0x06000000
STRIDE = 128


class Runner:
    def __init__(self, elf, tables, prefix="8298"):
        cpu = self.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(0, 0x3000000)
        with elf.open("rb") as binary:
            for part in ELFFile(binary).iter_segments():
                if part["p_type"] == "PT_LOAD":
                    cpu.mem_write(part["p_vaddr"], part.data())
        symbols = subprocess.check_output(["aarch64-none-elf-nm", "-n", elf], text=True)
        self.pc = {name[4:]: int(addr, 16) for line in symbols.splitlines() if " sub_" + prefix in line
                   for addr, _, name in [line.split()]}
        cpu.mem_map(CTX, 0x20000)
        cpu.mem_map(BASE, 0x80000)
        for address, data in tables.items():
            cpu.mem_map(BASE + address, len(data))
            cpu.mem_write(BASE + address, data)
        cpu.hook_add(UC_HOOK_BLOCK, self.block)

    def block(self, cpu, addr, size, _):
        # Isolate reconstruction from entropy decoding. Supply the number
        # of coefficients to select the constant, sparse and full paths.
        if addr == self.pc["829847B0"]:
            cpu.mem_write(CTX, struct.pack("<Q", self.coefficients))
            cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))
            return
        self.count += size // 4

    def run(self, name, regs, memory, coefficients, *, context=bytes(4096), limit=100000):
        self.coefficients = coefficients
        self.count = 0
        cpu = self.cpu
        cpu.mem_write(BASE, memory)
        cpu.mem_write(CTX, context)
        cpu.mem_write(CTX+16, struct.pack("<Q", 0x7f000))  # guest r1
        for r, value in enumerate(regs, 3):
            cpu.mem_write(CTX+(0 if r == 3 else 8*r), struct.pack("<Q", value))
        cpu.reg_write(UC_ARM64_REG_X0, CTX)
        cpu.reg_write(UC_ARM64_REG_X1, BASE)
        cpu.reg_write(UC_ARM64_REG_SP, CTX+0x1fff0)
        cpu.reg_write(UC_ARM64_REG_LR, STOP)
        cpu.emu_start(self.pc[name], STOP, count=limit)
        assert cpu.reg_read(UC_ARM64_REG_PC) == STOP
        return cpu.mem_read(CTX, 4096), cpu.mem_read(BASE, len(memory))


def fixtures():
    rng = Random(314159)
    src, dst, residual, state = 0x10000, 0x20000, 0x30000, 0x40000
    for i in range(16):
        data = bytearray(rng.randbytes(0x80000))
        out = dst + (i & 1)*8
        source = src + i
        coeff = 0x82ab7800 + (i % 8)*16
        yield "829865C8", (out,src+(i & 1)*8,residual,STRIDE), data, 0
        yield "82986820", (out,residual,STRIDE), data, 0
        yield "829869E8", (residual,src,out,STRIDE), data, 0
        for dest, step in ((out,32), (out,80), (out,256), (dst+i,124), (dst+i,128)):
            yield "829865C8", (dest,source,residual,step), data, 0
            yield "82986820", (dest,residual,step), data, 0
            yield "829869E8", (residual,src,dest,step), data, 0
        # Contiguous and offset rows, nonstandard weights (fallback), and
        # the shortest/longest guarded loop lengths on every byte alignment.
        struct.pack_into(">4f", data, 0x48000, .7, .3, 0, 0)
        for name in ("82986C28","82986CE0"):
            yield name, (source,dst,STRIDE,STRIDE,i%10,8,coeff), data, 0
            for rows, table in ((1,coeff),(8,0x48000),(16,coeff),(17,coeff)):
                yield name, (source,dst,STRIDE+1,STRIDE+3,rows,8,table), data, 0
        for offset in (1,STRIDE,STRIDE-1,STRIDE+1):
            yield "82986DA8", (source,source+offset,dst,STRIDE,i%8,7-i%8,coeff,0x50000), data, 0
        data[state:state+0x5000] = bytes(0x5000)
        for field, value in {0:0x54000,4:0x56000,8:0x57000,12:0x58000,176:STRIDE,312:0x59000,
                             544:out,552:src,568:residual,19392:0x60000}.items():
            struct.pack_into(">I", data, state+field, value)
        for index in range(19, 23):
            struct.pack_into(">I", data, 0x59000+4*index, 0x61000)
        for index in range(128):
            struct.pack_into(">f", data, 0x61000+4*index, rng.uniform(1,64))
        for count in (1,6,32):
            yield "82986FB8", (state,0,0,i%6), data, count

        # Exercise all six calls in a macroblock. The two chroma planes
        # have half the pitch of luma and their own prediction history.
        column = i % 6
        for field, value in {264:0x56000,268:0x56100,272:0x56200,440:STRIDE,
                             444:STRIDE//2,508:4096,512:5120}.items():
            struct.pack_into(">I", data, state+field, value)
        for count in (1,6,32):
            yield "829895E8", (state,1,column), data, count

        # Inline run-length path, independent of the stubbed entropy helper.
        # Cover both sides of the DC-only and sparse-transform thresholds.
        for field, value in {11132:1,18304:7,18308:7,18312:7,18316:7}.items():
            struct.pack_into(">I", data, state+field, value)
        for n in (0,1,2,10,11,64):
            data[state+712] = n
            yield "829895E8", (state,1,column), data, 0

        # Neighbour predictors and range decoder with a one-bit refill.
        for field, value in {528:8,944:0x66000,952:0x67000}.items():
            struct.pack_into(">I", data, state+field, value)
        data[0x66000:0x66100] = bytes(k%10 for k in range(256))
        for k in range(12):
            struct.pack_into(">I", data, state+840+4*k, k)
        for mode in (1,2):
            yield "82986448", (state,1,column,mode,0x68000), data, 0
        for field, value in {356:254,360:column*0x2468acdf,364:1,372:0x65000}.items():
            struct.pack_into(">I", data, state+field, value)
        data[state+18490:state+18600] = bytes([128])*110
        yield "82985530", (state,column,column%3), data, 0
        yield "82985410", (state,), data, 0


def check(before, after, game):
    # Read only the original vector masks and lookup tables in the existing
    # staged image, which is already in memory layout.
    with game.open("rb") as stream:
        stream.seek(8)
        offset = int.from_bytes(stream.read(4), "big")
        tables = {}
        for addr in (0x820f0000, 0x82ab0000):
            stream.seek(offset + addr-0x82000000)
            tables[addr] = stream.read(65536)
    baseline, candidate = Runner(before,tables), Runner(after,tables)
    counts = Counter()
    macroblocks = Counter()
    for name, regs, memory, count in fixtures():
        reference = baseline.run(name,regs,bytes(memory),count)
        result = candidate.run(name,regs,bytes(memory),count)
        for kind, expected, actual in zip(("register","memory"),reference,result):
            if expected != actual:
                at = next(i for i, (a,b) in enumerate(zip(expected,actual)) if a!=b)
                raise ValueError(f"{name} {regs} path {count} differs at {kind} byte {at:#x}")
        counts[name,count] += 1
        counts["old"] += baseline.count
        counts["new"] += candidate.count
        if name == "829895E8":
            macroblocks["old"] += baseline.count
            macroblocks["new"] += candidate.count
    old, new = counts.pop("old"), counts.pop("new")
    print(f"PASS: {sum(counts.values())} ARM64 jobs, identical guest state and memory.")
    print(f"Executed guest-worker ARM64 instructions in these fixtures: {old} -> {new}.")
    print(f"Six-block jobs alone: {macroblocks['old']} -> {macroblocks['new']}.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("before", type=Path)
    cli.add_argument("after", type=Path)
    cli.add_argument("program", type=Path)
    args = cli.parse_args()
    check(args.before, args.after, args.program)
