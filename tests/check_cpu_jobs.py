"""Run identical synthetic gameplay inputs on two private Switch executables."""
import argparse
from collections import Counter
from pathlib import Path
from random import Random
import struct
import subprocess

from check_block_jobs import Gameplay, ROOT, VTABLE, POOL, TARGET, CALLBACK
from check_movie_jobs import BASE, CTX, UC_ARM64_REG_LR, UC_ARM64_REG_PC
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_FPCR

# The ARM64 build stores the host FPCR mirror at ctx.fpscr.csr.
CSR = 332
FLUSH = (1 << 24) | (1 << 19)


class CPU(Gameplay):
    def __init__(self, elf, constants):
        super().__init__(elf)
        self.cpu.mem_map(BASE + 0x80000, 0x180000)
        self.cpu.mem_map(BASE + 0x82000000, len(constants))
        self.cpu.mem_write(BASE + 0x82000000, constants)
        self.direct.update({self.pc[k]: k for k in (
            "821FF7B8", "822928B8", "82238D98", "827F1D00", "822347B0", "822BFB00",
            "8222A210", "821DA1D0")})
        symbols = subprocess.check_output(["aarch64-none-elf-nm", "-g", elf], text=True)
        self.copy = next((int(s.split()[0], 16) for s in symbols.splitlines()
                          if s.endswith(" T Ra3CopyBlocks")), None)

    def block(self, cpu, addr, size, user):
        if addr == self.copy:
            # The native worker itself is exercised by the multithreaded
            # host test. Here check its ABI, range and complete guest state.
            dst, src, n = [cpu.reg_read(reg) for reg in (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2)]
            assert 0x40000 <= n <= abs(dst-src)
            assert BASE <= min(dst, src) and max(dst, src)+n <= BASE+0x200000
            cpu.mem_write(dst, bytes(cpu.mem_read(src, n)))
            self.requests.append((dst, src, n))
            cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))
            return
        super().block(cpu, addr, size, user)
        if addr == CALLBACK and "indirect" in self.returns:
            cpu.mem_write(CTX, struct.pack("<Q", self.returns["indirect"]))
        if addr in self.direct and self.direct[addr] == "821DA1D0":
            # Simulate advancing past the final item in this synthetic list.
            cpu.mem_write(BASE + 0x7f000 - 128 + 80, bytes(4))
        if addr in self.direct:
            cpu.mem_write(CTX, struct.pack("<Q", self.returns.get(self.direct[addr], 0)))
            if self.direct[addr] in ("821FF7B8", "822928B8") and self.returns.get("clobber_fp"):
                # A callee can replace FP registers and leave vector flush mode
                # enabled. Check the reload and scalar-mode restoration too.
                cpu.mem_write(CTX + 352, struct.pack("<14d", *[k + 0.125 for k in range(14)]))
                cpu.mem_write(CTX + CSR, struct.pack("<I", FLUSH))
                cpu.reg_write(UC_ARM64_REG_FPCR, FLUSH)

    def execute_job(self, name, args, memory, ctx, returns):
        self.trace, self.requests, self.returns = [], [], returns
        self.cpu.reg_write(UC_ARM64_REG_FPCR, struct.unpack_from("<I", ctx, CSR)[0] & FLUSH)
        result = self.run(name, args, memory, 0, context=ctx, limit=5000000)
        return *result, self.trace, self.cpu.reg_read(UC_ARM64_REG_FPCR)


def lookup_fixtures():
    rng = Random(2619)
    state, buckets, key_addr, chain = ROOT, 0x20000, 0x40000, POOL
    stack = 0x7f000 - 16
    memory = rng.randbytes(0x80000)
    for i in range(96):
        buf = bytearray(memory)
        ctx = rng.randbytes(4096)
        count = (1, 7, 128, 511)[i % 4]
        key = (0, 0xffffffff, 0x80000000, rng.getrandbits(32))[i // 4 % 4]
        depth = (0, 1, 6, 63, 3, 17)[i // 16]
        table = buckets if i % 5 else stack + 4 - 4*count
        struct.pack_into(">II", buf, state+4, table, count)
        struct.pack_into(">I", buf, table+4*count, rng.getrandbits(32))
        struct.pack_into(">I", buf, table+4*(key % count), chain if depth else 0)
        struct.pack_into(">I", buf, key_addr, key)
        for j in range(depth):
            value = key if j+1 == depth and i % 3 else key ^ (j+1)
            struct.pack_into(">I4xI", buf, chain+16*j, value, chain+16*(j+1) if j+1 < depth else 0)
        dest = (key_addr, buckets, chain, stack-4, stack, stack+4, 0x30000)[i % 7]
        for name in ("821E31E8", "823005A0"):
            yield name, (dest, state, key_addr), bytes(buf), ctx, {}, False

    # Null pointers, disabled records, direct matches, and advancing a list.
    obj, links, record, value = buckets, 0x22000, 0x28000, 0x30000
    for i in range(64):
        buf = bytearray(memory)
        branch = i % 8
        def word(offset, data):
            struct.pack_into(">I", buf, offset, data)
        word(ROOT, obj if branch else 0)
        word(obj+12, links if branch != 1 else 0)
        word(key_addr, 0 if branch == 2 else 43)
        word(obj+8, 2 if branch == 3 else (0 if i < 32 else 3))
        word(links+12, record if branch in (4, 5) else 0)
        word(links+20, POOL if branch in (6, 7) else 0)
        word(POOL+12, record)
        word(POOL+148, VTABLE)
        word(POOL+152, i // 8)
        word(record, VTABLE)
        word(VTABLE, TARGET)
        word(VTABLE+12, TARGET)
        word(value, 43 if branch in (4, 6) else 77)
        yield "821DC6F8", (ROOT, key_addr), bytes(buf), rng.randbytes(4096), {"indirect": value}, False


def terrain_fixtures():
    rng = Random(2620)
    grid = 0x24000
    memory = bytearray(rng.randbytes(0x80000))
    struct.pack_into(">III", memory, grid + 36, 64, 64, 8)
    struct.pack_into(">I", memory, grid + 68, POOL)
    edges = [-0.0, 0.0, -7.25, 8.5, 52.875, 54.0, 1e5, -1e5, 1e-39, -1e-39,
             float("inf"), -float("inf"), float("nan")]
    for i in range(256):
        ctx = bytearray(4096)
        ctx[352:] = rng.randbytes(len(ctx)-352)
        struct.pack_into("<I", ctx, CSR, FLUSH if i & 1 else 0)
        coords = ((edges[i % len(edges)], edges[i // len(edges)]) if i < len(edges)**2
                  else (rng.uniform(-6, 52), rng.uniform(-6, 52)))
        struct.pack_into("<dd", ctx, 360, *coords)
        struct.pack_into(">I", memory, ROOT + 20, grid if i % 23 else 0)
        output = (0, 0x40000, POOL, 0x7f000 - 96)[i // 2 % 4]
        yield "822F7540", (ROOT, 0, 0, output), bytes(memory), bytes(ctx), {"clobber_fp": 1}, False


def copy_boundaries():
    rng = Random(2621)
    mem = rng.randbytes(0x80000)
    ctx = rng.randbytes(4096)
    # Disjoint ranges, exact adjacency, overlaps, and the low heap boundary.
    # The complete memory comparison checks gaps and bytes past the tail.
    for n in (15, 16, 17, 31, 63, 126, 127, 128, 129, 143, 144, 255, 256, 257, 511, 896):
        for src in (0xfffb, 0x10001, 0x10004, 0x10007):
            for dst in (0x30000, 0x30018, src+n, src+n-1, src-3):
                yield "8281C940", (dst, src, n), mem, ctx, {}, False
    for offset in range(16):
        for dst in (0xffc0, 0x10000, 0x30000):
            yield "821D38B0", (dst + offset, 0x10000, 1152), mem, ctx, {}, False
    large = rng.randbytes(0x200000)
    for extra in (-128, 0, 1, 127):
        for off in (1, 4):
            yield "8281C940", (0x100000, 0x10000 + off, 0x40080 + extra), large, ctx, {}, extra >= 0


def fixtures():
    yield from lookup_fixtures()
    yield from terrain_fixtures()
    yield from copy_boundaries()
    rng = Random(2618)
    ctx = bytearray(4096)
    ctx[352:] = rng.randbytes(len(ctx)-352)
    mem = rng.randbytes(0x80000)
    for n in (1023, 1024, 1025, 1152, 2047, 2048, 2049, 4096, 8191):
        for off in (0, 1, 4, 7, 8):
            for gap in (0, 32, -64, 0x20000):
                yield "8281C940", (0x30000+gap, 0x30000+off, n), mem, bytes(ctx), {}, False
    for n in (1024, 2048, 2176, 4096, 8192):
        for off in (0, 1, 16, 128, 0x20000):
            yield "821D38B0", (0x30000+off, 0x30000, n), mem, bytes(ctx), {}, False
    for off in range(16):
        for n in (128, 896, 1152, 3200):
            yield "821D38B0", (0x50000+off, 0x20000+15-off, n), mem, bytes(ctx), {}, False
    large = rng.randbytes(0x200000)
    for name, block in (("821D38B0", 1024), ("8281C940", 128)):
        for extra in (-128, 0, 128):
            n = 0x40000 + block + extra
            yield name, (0x100000, 0x10000, n), large, bytes(ctx), {}, extra >= 0
        yield name, (0x11000, 0x10000, n), large, bytes(ctx), {}, False
        # Guest image pages are not eligible for the parallel heap path.
        yield name, (0x100000, 0x82010000, n), large, bytes(ctx), {}, False

    for bits in (0, 1, 0x8000000000000000, 0x0010000000000000, 0x7fefffffffffffff,
                 0x7ff0000000000000, 0x7ff80000000000ab, 0xfff0000000000010):
        edge = bytearray(ctx)
        struct.pack_into("<Q", edge, 360, bits)
        yield "821F9738", (ROOT,), mem, bytes(edge), {}, False

    for i in range(48):
        data = bytearray(mem)
        def word(a, x):
            struct.pack_into(">I", data, a, x)
        # Two input bodies per constraint. Include repeated dependencies,
        # aliasing, a zero-length list and multiple passes on the same data.
        count = (0, 1, 4, 16)[i % 4]
        word(ROOT+16, POOL)
        word(ROOT+100, count)
        word(ROOT+200, (i//4) % 4)
        for k in range(count):
            for offset in (12, 28):
                word(POOL+256*k+offset, 0x20000+64*rng.randrange(10))
        if i >= 24:
            for j in range(160):
                struct.pack_into(">f", data, 0x20000+4*j, rng.uniform(-500, 500))
        yield "828798A8", (ROOT,), bytes(data), bytes(ctx), {}, False
        # Terrain lookups with/without an output, both interpolation
        # directions, out-of-bounds and empty grids.
        grid = 0x24000
        word(ROOT+20, grid if i >= 2 else 0)
        word(grid+36, 64)
        word(grid+40, 64)
        word(grid+44, 8)
        word(grid+68, POOL)
        struct.pack_into("<dd", ctx, 360, (i % 6) * 0.25, 1e4 if i % 7 == 0 else (i % 5) * 0.25)
        yield "822F7540", (ROOT, 0, 0, 0x40000 if i % 2 else 0), bytes(data), bytes(ctx), {}, False

        # Direct filter, inactive nodes, and forced single-object path.
        rect = 0x30000
        for off in (0, 44, 52):
            word(VTABLE+off, TARGET)
        word(ROOT, VTABLE)
        word(ROOT+124, POOL)
        for off in (0, 4, 8, 12):
            word(rect+off, 0 if i % 3 == 0 else off)
        for k in range(6):
            word(POOL+512*k+308, POOL+512*(k+1) if k < 5 else 0)
            data[POOL+512*k+316] = 8 if (i+k) % 2 else 0
        reply = {"82238D98": 0x44000, "827F1D00": i % 2, "822BFB00": POOL}
        yield "822C89F0", (ROOT, rect, ROOT), bytes(data), bytes(ctx), reply, False

    # With two NaNs the operand order can affect which payload and sign
    # survive. Compare raw words across repeated updates of shared bodies.
    edge_words = (0, 0x80000000, 1, 0x7fffff, 0x7fc11234, 0xffc50920,
                  0x7f800001, 0xff800002, 0x7f800000, 0xff800000, 0x3f800000, 0x7f7fffff)
    for i in range(64):
        data = bytearray(mem)
        for a, size in ((0x20000, 0x600), (POOL, 0x2000)):
            data[a:a+size] = struct.pack(f">{size//4}I", *rng.choices(edge_words, k=size//4))
        count = rng.randrange(1, 25)
        struct.pack_into(">I", data, ROOT+16, POOL)
        struct.pack_into(">I", data, ROOT+100, count)
        struct.pack_into(">I", data, ROOT+200, rng.randrange(1, 5))
        for k in range(count):
            for off in (12, 28):
                struct.pack_into(">I", data, POOL+256*k+off, 0x20000+64*rng.randrange(20))
        yield "828798A8", (ROOT,), bytes(data), bytes(ctx), {}, False


def check(before, after):
    constants = bytearray(0x100000)
    struct.pack_into(">f", constants, 0xa122c, 1.0)
    struct.pack_into(">f", constants, 0x30000-12984, 1.0)
    constants[0xcc000:0xcf000] = Random(37).randbytes(0x3000)
    old, new = (CPU(elf, bytes(constants)) for elf in (before, after))
    cases, baseline, changed, direct = Counter(), Counter(), Counter(), Counter()
    for name, args, mem, ctx, returns, parallel in fixtures():
        expected = old.execute_job(name, args, mem, ctx, returns)
        actual = new.execute_job(name, args, mem, ctx, returns)
        for label, a, b in zip(("registers", "memory", "callbacks", "FPCR"), expected, actual):
            if a != b:
                raise ValueError(f"{name} {args} job {cases[name]} differs in {label}")
        if len(new.requests) != int(parallel):
            raise ValueError(f"Wrong worker choice for {name} {args}")
        if old.copy is not None and old.requests != new.requests:
            raise ValueError(f"Copy worker arguments changed for {name} {args}")
        direct.update(n for n, _ in new.trace if n != "indirect")
        cases[name] += 1
        if not parallel:  # Never count an intercepted memcpy as zero instructions.
            baseline[name] += old.count
            changed[name] += new.count
    for name in cases:
        print(f"{name}: {cases[name]} cases, serial ARM64 instructions {baseline[name]} -> {changed[name]}")
    if set(new.direct.values()) - {"828D07F8", "828D0AA8"} - direct.keys():
        raise ValueError(f"Incomplete call coverage: {direct}")
    print(f"PASS: {sum(cases.values())} jobs, matching CPU state, callbacks and guest memory.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
