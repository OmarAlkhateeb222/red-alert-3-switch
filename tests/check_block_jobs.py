"""Compare ARM64 gameplay loops and the state visible to each simulated callee."""
import argparse
from collections import Counter
from pathlib import Path
from random import Random
import struct

from check_movie_jobs import BASE, CTX, Runner, UC_ARM64_REG_LR, UC_ARM64_REG_PC


# Use a single synthetic target in the EN/ES dispatch table. Direct calls are
# intercepted at their real entry points. No game files or saves are loaded.
CALLBACK = 0x6100000
TARGET = 0x821B0000
ROOT = 0x10000
TABLE = 0x20000
MASK = 0x30000
VTABLE = 0x40000
POOL = 0x50000


class Gameplay(Runner):
    def __init__(self, elf):
        super().__init__(elf, {}, "82")
        for addr in (CALLBACK, BASE + 0x82C30000, BASE + 0x82B0C000):
            self.cpu.mem_map(addr, 4096)
        self.cpu.mem_write(CALLBACK, bytes.fromhex("c0035fd6"))  # ARM64 ret
        self.cpu.mem_write(BASE + 0x82C30000, struct.pack("<Q", CALLBACK))
        self.cpu.mem_write(BASE + 0x82B0C8C0, struct.pack(">I", ROOT))
        self.direct = {self.pc[name]: name for name in ("828D07F8", "828D0AA8")}

    def block(self, cpu, addr, size, _):
        if addr != CALLBACK and addr not in self.direct:
            self.count += size // 4
            return
        # Check all registers at the boundary, including the guest link
        # register. Clobber scratch registers before returning to the caller.
        self.trace.append((self.direct.get(addr, "indirect"), bytes(cpu.mem_read(CTX, 4096))))
        cpu.mem_write(CTX + 8*9, bytes([len(self.trace) % 256])*32)
        cpu.mem_write(CTX, struct.pack("<Q", len(self.trace) % 3 if addr == CALLBACK else 0))
        cpu.reg_write(UC_ARM64_REG_PC, cpu.reg_read(UC_ARM64_REG_LR))

    def execute(self, name, args, memory, context):
        self.trace = []
        state = self.run(name, args, memory, 0, context=context, limit=200000)
        return *state, self.trace


class ChangingLists(Gameplay):
    """Simulate a callback that edits the list being walked."""

    def block(self, cpu, addr, size, user):
        super().block(cpu, addr, size, user)
        if addr != CALLBACK:
            return
        lr = struct.unpack_from("<Q", self.trace[-1][1], 256)[0]

        def word(offset, value):
            cpu.mem_write(BASE + offset, struct.pack(">I", value))

        if len(self.trace) == 1:
            # The current successor is already known. Its flags are not.
            word(POOL + 308, 0)
            cpu.mem_write(BASE + POOL + 512 + 316, b"\x08")
            cpu.mem_write(BASE + POOL + 1024 + 316, b"\x00")
            # Replace the mask, including non-boolean enabled values.
            word(ROOT + 548, MASK + 128)
            word(ROOT + 564, MASK + 128)
            cpu.mem_write(BASE + MASK + 128, bytes([0, 255, 0, 2]))
        if lr == 0x822370F8:
            word(ROOT + 484, TABLE + 8)


def check_mutation(before, after):
    old, new = ChangingLists(before), ChangingLists(after)
    for flags in (0, 4, 8):
        memory = bytearray(0x80000)

        def word(offset, value):
            struct.pack_into(">I", memory, offset, value)

        for offset in (0, 48, 156, 232):
            word(VTABLE + offset, TARGET)
        word(ROOT, VTABLE)
        word(ROOT + 124, POOL)
        for offset in (376, 380, 480):
            word(ROOT + offset, TABLE)
        word(ROOT + 484, TABLE + 16)
        word(ROOT + 548, MASK)
        word(ROOT + 564, MASK)
        memory[ROOT + 316] = flags
        memory[MASK] = 1
        for i in range(4):
            node = POOL + 512*i
            word(TABLE + 4*i, node)
            word(node, VTABLE)
            word(node + 308, node + 512 if i < 3 else 0)
            memory[node + 316] = 8 if i in (0, 2) else 0
        for name, args, count in (("82236FB0", (ROOT,), 9 if flags == 4 else 5),
                                  ("822C89F0", (ROOT, 0, ROOT), 2)):
            job = name, args, bytes(memory), bytes(4096)
            expected = old.execute(*job)
            if len(expected[2]) != count or new.execute(*job) != expected:
                raise ValueError(f"{name} callback mutation mismatch with flags {flags}")
    print("PASS: 6 list and mask changes inside callbacks.")


def fixtures():
    rng = Random(2616)
    def word(offset, value):
        struct.pack_into(">I", memory, offset, value)

    for count in (0, 1, 3, 16, 64, 127):
        for pattern in range(4):
            memory = bytearray(0x80000)
            context = bytearray(4096)
            context[48:104] = rng.randbytes(56)
            context[256:264] = rng.randbytes(8)

            for offset in (0, 48, 156, 232):
                word(VTABLE + offset, TARGET)
            word(ROOT, VTABLE)
            word(ROOT + 124, POOL if count else 0)
            word(ROOT + 380, TABLE)
            word(ROOT + 548, MASK)
            word(ROOT + 564, MASK)
            word(ROOT + 480, TABLE)
            word(ROOT + 484, TABLE + 4*count)
            memory[ROOT + 316] = 8 if pattern & 1 else 0
            for i in range(count):
                obj = POOL + 512*i
                word(TABLE + 4*i, obj)
                word(obj, VTABLE)
                word(obj + 308, obj + 512 if i+1 < count else 0)
                active = (False, True, i % 2 == 0, rng.randrange(2) == 1)[pattern]
                memory[MASK + i] = int(active)
                memory[obj + 316] = 8 if active else 0
            active = sum(memory[MASK:MASK+count])
            yield "82236FB0", (ROOT,), bytes(memory), bytes(context), count + active
            yield "822C89F0", (ROOT, 0, ROOT), bytes(memory), bytes(context), active

            # Allocation list with a direct call, a miss or an early return.
            memory = bytearray(0x80000)
            word(ROOT, TABLE)
            word(ROOT + 4, count+1)
            word(ROOT + 16, 0 if pattern == 0 else 8)
            word(ROOT + 24, MASK)
            word(ROOT + 32, 64)
            if pattern >= 2:
                word(TABLE + 24*count + 4, POOL)
                word(POOL + 12, POOL + 128)
                word(POOL + 24, count + 1)
                word(POOL + 128, TABLE)
            yield "828D0DB0", (ROOT, 1), bytes(memory), bytes(context), int(pattern != 0)

    # Exhaust a block and follow empty successors after the allocator call.
    # The final candidate can be empty or can still have space.
    for depth in (0, 1, 3, 31, 127):
        for available in ((False, True) if depth else (False,)):
            memory = bytearray(0x80000)
            word(ROOT, TABLE)
            word(ROOT + 4, 1)
            word(ROOT + 16, 8)
            word(ROOT + 24, MASK)
            word(TABLE + 4, POOL)
            word(POOL + 12, 0x60000)
            word(POOL + 24, 1)
            for i in range(depth + 1):
                node = POOL + 64*i
                word(node, node + 64 if i < depth else 0)
                if i and i == depth and available:
                    word(node + 12, 0x60040)
            yield "828D0DB0", (ROOT, 8), bytes(memory), rng.randbytes(4096), 1


def check(before, after):
    old, new = Gameplay(before), Gameplay(after)
    totals, previous, current = Counter(), Counter(), Counter()
    for name, args, memory, context, calls in fixtures():
        expected = old.execute(name, args, memory, context)
        actual = new.execute(name, args, memory, context)
        if len(expected[2]) != calls:
            raise ValueError(f"{name}: expected {calls} callbacks, saw {len(expected[2])}")
        for part, x, y in zip(("registers", "guest memory", "call sequence and state"), expected, actual):
            if x != y:
                raise ValueError(f"{name} fixture {totals[name]} changed {part}")
        totals[name] += 1
        previous[name] += old.count
        current[name] += new.count
    for name in totals:
        print(f"{name}: {totals[name]} jobs, {previous[name]} -> {current[name]} instructions")
    print(f"PASS: {sum(totals.values())} jobs with identical registers, memory and calls.")
    print(f"ARM64 instructions: {sum(previous.values())} -> {sum(current.values())}")
    check_mutation(before, after)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    check(args.before, args.after)
