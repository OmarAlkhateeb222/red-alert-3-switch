"""Compare two linked ARM64 mixers using silent, impulse and synthetic buffers."""
import argparse
from collections import Counter
from pathlib import Path
from random import Random
import struct

from check_movie_jobs import Runner, BASE
from mixer_locals import WORKERS

SCRATCH = 0x82b30000


class Mixer(Runner):
    def block(self, cpu, addr, size, _):
        self.count += size // 4

    def mix(self, name, args, data, context):
        self.cpu.mem_write(BASE + SCRATCH, bytes(65536))
        state, memory = self.run(name, args, data, 0, context=context, limit=1000000)
        return state, memory, self.cpu.mem_read(BASE + SCRATCH, 65536)


def fixtures():
    rng = Random(1337)
    src, dest, state = 0x20000, 0x30000, 0x10000
    for i in range(8):
        data = bytearray(0x80000)
        context = bytearray(4096)
        context[352:] = rng.randbytes(len(context) - 352)
        struct.pack_into("<d", context, 360, (0, 1, -1, .25)[i % 4])
        if i == 1:
            struct.pack_into(">f", data, src, 1.)
        elif i > 1:
            for off in (src, dest, 0x40000):
                struct.pack_into(">8192f", data, off, *(rng.uniform(-1, 1) for _ in range(8192)))
        for name in ("8284D7D0", "8284D6B0"):
            for offset, count in ((0, 64), (0, 512), (4, 87), (16, 256)):
                yield name, (dest+offset, src+offset, 0, count), data, context
        yield "82857030", (dest, dest+0x4000, src), data, context
        yield "828564A0", (dest, dest+0x4000, src), data, context
        struct.pack_into(">I", data, state+76, 0x40000)
        data[state+56+i%2] = i
        yield "82857D40", (state, i%2, src, dest), data, context
        data[src:src+128] = rng.randbytes(128)
        yield "8284A718", (state, src, dest), data, context
        struct.pack_into(">II", data, state, i, i<<28)
        for count in (8, 64, 256):
            yield "82844E68", (state, count, 0x40000, dest, state, state+4, 32768+i*8000), data, context
        data[state+76] = i%2
        struct.pack_into(">II", data, 0x6000c, 0x18000, 0x19000)
        for obj, buf in ((0x18000, 0x40000), (0x19000, 0x50000)):
            struct.pack_into(">I", data, obj+4, buf)
            struct.pack_into(">H", data, obj+14, 1024)
        yield "8284F588", (state, 0x30000, 1+i%2), data, context


def check(before, after, program):
    with program.open("rb") as stream:
        stream.seek(8)
        offset = int.from_bytes(stream.read(4), "big")
        stream.seek(offset+0x20000)
        tables = {0x82020000: stream.read(0xc0000), SCRATCH: bytes(65536)}
    old, new = (Mixer(elf, tables, "828") for elf in (before, after))
    counts, previous, current = Counter(), Counter(), Counter()
    for name, args, data, context in fixtures():
        if name not in WORKERS:
            continue
        expected = old.mix(name, args, bytes(data), bytes(context))
        actual = new.mix(name, args, bytes(data), bytes(context))
        for region, x, y in zip(("registers", "memory", "scratch"), expected, actual):
            if x != y:
                at = next(j for j, (v, w) in enumerate(zip(x, y)) if v != w)
                raise ValueError(f"{name} {args} differs in {region} at {at:#x}")
        counts[name] += 1
        previous[name] += old.count
        current[name] += new.count
    if set(counts) != set(WORKERS):
        raise ValueError("Untested mixer worker")
    for name in counts:
        print(f"{name}: {counts[name]} jobs, {previous[name]} -> {current[name]} instructions")
    print(f"PASS: {sum(counts.values())} jobs with identical registers, memory and scratch buffers.")
    print(f"ARM64 instructions: {sum(previous.values())} -> {sum(current.values())}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("program", type=Path)
    args = parser.parse_args()
    check(args.before, args.after, args.program)
