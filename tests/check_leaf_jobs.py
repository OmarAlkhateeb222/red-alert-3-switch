"""Compare two private ARM64 builds on synthetic memory and transform jobs."""
import argparse
from collections import Counter
from pathlib import Path
from random import Random
import struct

from check_movie_jobs import BASE, Runner


class LeafRunner(Runner):
    def block(self, cpu, addr, size, _):
        self.count += size // 4


def fixtures():
    rng = Random(2718)
    src, dst, state = 0x10000, 0x30000, 0x50000
    for i in range(16):
        mem = bytearray(0x80000)
        mem[src:src+0x10000] = rng.randbytes(0x10000)
        mem[dst:dst+0x10000] = rng.randbytes(0x10000)
        ctx = bytearray(4096)
        ctx[352:] = rng.randbytes(len(ctx) - 352)
        struct.pack_into("<d", ctx, 360, (i - 8) * .25)

        # All alignments, tail sizes, loop thresholds, aliasing and early exits.
        for n in (0, 1, 7, 8, 15, 31, 32, 63, 127, 128, 129, 1024, 4096):
            yield "8281C940", (dst+i, src+(i*7)%16, n), mem, ctx
        yield "8281C940", (src+i, src+i, 256), mem, ctx
        for n in (128, 896, 1024, 1152, 4096):
            yield "821D38B0", (dst, src, n), mem, ctx
        for n in (1, 3, 4, 5, 32):
            yield "829A3F60", (dst, i, src, n), mem, ctx

        # Empty and nonempty tree walks with both conditional exits.
        if i:
            struct.pack_into(">I", mem, state, state+16)
            for j in range(1, i):
                struct.pack_into(">I", mem, state+16*j+4, state+16*(j+1))
        yield "82835820", (state,), mem, ctx

        # Compare short and long matches against the same byte window.
        for field, value in {44: 255, 48: src, 56: 4096, 60: 0x20000, 68: 0x40000,
                             112: 1024, 120: 258, 124: 2, 128: 8, 144: 16, 148: 128}.items():
            struct.pack_into(">I", mem, state+field, value)
        n = (0, 2, 3, 8, 15, 63, 129, 260)[i % 8]
        mem[src+1024:src+1024+n] = mem[src:src+n]
        yield "828D7330", (state, 0), mem, ctx

        # Floating-point controls must retain their original behavior.
        struct.pack_into(">32f", mem, src, *(rng.uniform(-5, 5) for _ in range(32)))
        for out in (dst, src, src+64):
            yield "827F6A50", (out, src, src+64), mem, ctx
        yield "821F9738", (dst, dst+4), mem, ctx

        # The guarded integer lookup path must preserve the bucket, iterator,
        # scratch stack and all register bits on both hits and misses.
        buckets, chain, query = 0x40000, 0x41000, 0x42000
        key = (0, 0x7fffffff, 0x80000000, 0xffffffff)[i % 4]
        count = (1, 3, 16, 127)[i // 4]
        struct.pack_into(">II", mem, state+4, buckets, count)
        struct.pack_into(">I", mem, buckets+4*count, 0x43000)
        for depth, hit in ((0, False), (1, True), (4, False), (32, True), (128, False)):
            struct.pack_into(">I", mem, buckets+4*(key % count), chain if depth else 0)
            for j in range(depth):
                following = chain+16*(j+1) if j+1 < depth else 0
                value = key if hit and not following else key ^ (1+j)
                struct.pack_into(">I4xI", mem, chain+16*j, value, following)
            struct.pack_into(">I", mem, query, key)
            for name in ("821E31E8", "823005A0"):
                yield name, (query if i & 1 else dst, state, query), mem, ctx


def check_fp_boundaries(old, new):
    # Synthetic tables and inputs that exposed bit differences in an earlier
    # version of the pass. Check subnormals and overlapping unaligned stores,
    # including scratch memory and register bits that do not reach the output.
    for runner in (old, new):
        runner.cpu.mem_write(BASE + 0x82000000, bytes(0x40000))
        runner.cpu.mem_map(BASE + 0x82040000, 0x10000)
        runner.cpu.mem_map(BASE + 0x82160000, 0x10000)
    tiny = struct.pack(">I", 0x6000) * 0x20000
    for name, args, data in (
        ("829C2DB8", (0x10000, 0x20000, 16), tiny),
        ("828654A8", (0x10000, 0x20000), tiny),
        ("82A61710", (0x10000, 4, 0x20003, 0x20002, 0x20001), bytes(0x80000)),
    ):
        if old.run(name, args, data, 0) != new.run(name, args, data, 0):
            raise ValueError(f"FP boundary changed for {name}")
    print("PASS: three floating-point boundary cases.")


def check(before, after, program):
    with program.open("rb") as stream:
        stream.seek(8)
        offset = int.from_bytes(stream.read(4), "big")
        stream.seek(offset)
        tables = {0x82000000: stream.read(0x40000)}
    old, new = (LeafRunner(elf, tables, "82") for elf in (before, after))
    counts, previous, current = Counter(), Counter(), Counter()
    for name, args, data, context in fixtures():
        expected = old.run(name, args, bytes(data), 0, context=bytes(context))
        actual = new.run(name, args, bytes(data), 0, context=bytes(context))
        for region, x, y in zip(("registers", "memory"), expected, actual):
            if x != y:
                at = next(j for j, (v, w) in enumerate(zip(x, y)) if v != w)
                raise ValueError(f"{name} {args} differs in {region} at {at:#x}")
        counts[name] += 1
        previous[name] += old.count
        current[name] += new.count
    for name in counts:
        print(f"{name}: {counts[name]} jobs, {previous[name]} -> {current[name]} instructions")
    print(f"PASS: {sum(counts.values())} jobs with identical registers and memory.")
    print(f"ARM64 instructions: {sum(previous.values())} -> {sum(current.values())}")
    check_fp_boundaries(old, new)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("program", type=Path)
    args = parser.parse_args()
    check(args.before, args.after, args.program)
