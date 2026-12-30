"""Check the actual linked ARM64 texture and mesh comparison with synthetic data."""
import argparse
import random
import subprocess
import sys
from pathlib import Path

from switch_build import root

sys.path.insert(0, str(root / "out/movie-test-deps"))
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2,
                                 UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP)


def check(elf):
    symbols = subprocess.check_output(["aarch64-none-elf-nm", "-n", elf], text=True)
    entry, = [int(line.split()[0], 16) for line in symbols.splitlines()
              if line.endswith(" _ZN3ra33gpu2ui10equalBytesEPKSt4byteS4_m")]
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(0, 0x3000000)
    with elf.open("rb") as binary:
        for part in ELFFile(binary).iter_segments():
            if part["p_type"] == "PT_LOAD":
                cpu.mem_write(part["p_vaddr"], part.data())
    # Disjoint buffers ending at unmapped guard pages, with a separate stack.
    a, b, stop = 0x4100000, 0x4200000, 0x4300000
    for addr in (a, b, stop):
        cpu.mem_map(addr, 0x20000)

    def equal(x, y, n):
        cpu.reg_write(UC_ARM64_REG_X0, x)
        cpu.reg_write(UC_ARM64_REG_X1, y)
        cpu.reg_write(UC_ARM64_REG_X2, n)
        cpu.reg_write(UC_ARM64_REG_SP, stop+0x1fff0)
        cpu.reg_write(UC_ARM64_REG_LR, stop)
        cpu.emu_start(entry, stop, count=2000000)
        if cpu.reg_read(UC_ARM64_REG_PC) != stop:
            raise RuntimeError("Comparison did not return")
        return cpu.reg_read(UC_ARM64_REG_X0) & 0xffffffff

    rng = random.Random(268)
    tests = 0
    for n in (0, 1, 7, 15, 16, 63, 64, 65, 127, 255, 256, 257, 511, 512, 1023,
              1024, 1025, 4095, 4096, 4097, 5375, 5376, 5377, 65533, 131072):
        payload = rng.randbytes(n)
        for x, y in [(a+0x20000-n, b+0x20000-n), (a+1, b+7)]:
            if y+n > b+0x20000:
                continue
            if n:
                cpu.mem_write(x, payload)
                cpu.mem_write(y, payload)
            if equal(x, y, n) != 1:
                raise RuntimeError(f"Rejected matching {n}-byte sources")
            tests += 1
            offsets = range(n) if n <= 1025 else sorted({0, 255, 256, 2303, 2304, n-1, n//2,
                                                        *rng.sample(range(n), 24)})
            for i in offsets:
                cpu.mem_write(y+i, bytes([payload[i] ^ (1 << (i%8))]))
                if equal(x, y, n) != 0:
                    raise RuntimeError(f"Missed changed byte {i} of {n}")
                cpu.mem_write(y+i, payload[i:i+1])
                tests += 1
            if n >= 4096:
                for i in range(256, 2304, 256):
                    cpu.mem_write(y+i, bytes([payload[i] ^ 128]))
                if equal(x, y, n) != 0:
                    raise RuntimeError("Repeated differences cancelled out")
                tests += 1
    print(f"PASS: {tests} ARM64 comparisons with single-bit edits, odd alignments and guard pages.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    check(parser.parse_args().elf)
