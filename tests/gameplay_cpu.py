"""Target profiled EN/ES CPU loops after the existing register passes."""
from collections import Counter
from hashlib import sha256
import re

import code_layout
import leaf_locals
import movie_simd


# Digests cover the full input bodies after the normal lowering steps. Never
# apply a loop shortcut to a different translation or to an unrecognized ABI.
WORKERS = {
    "8228E770": "d8e5afee6aa056c93305a08320a176f51793d5448cab6a8ec9cab664ae87b453",
    "822551F8": "593cffe7f16ae55934174680f43a220e4907c232ebb6498c53aa40b6611532b4",
    "8225D950": "d66b588d09113a5c2cf75ee279e4f7b62e773fc3a2e3b7a616ad93e9810753e9",
    "822C89F0": "0dd52b0abe4a62e4925edaaa9900f8e7fc262a03c672934c3edc6be2d8bf9131",
    "828798A8": "554354f57870e8d889a44e961a7832797bbb9fcfd8fac8960dd282e3392e27c6",
    "822F7540": "1f974899af9b6b52005d2937971c1b1d19035829e159acb15d3c03a1bdc335f5",
    "821F9738": "74432a560bc4b83713b952dc5a090b96c5ac5fa1cb31fb8b9bd08b3ba840b711",
    "8281C940": "23436fdb1a7fa6cbcc53b62130b71eababd8816c77b90a3489c1d41ecc8ffd5c",
    "821D38B0": "15972168216bcd64183fcfd3a9f08d8ea48aecd8bbd8dc7f3a7f9315de54628b",
    "821E31E8": "d54fb4bbd67bb675ccf41e5082147f9be9feb376dac31cdb20299fa3f46f0620",
    "823005A0": "62aef8dbb5dce040b316c7934d18ddae8fb9bdc0ec9ce34db7181a2e448f4c29",
    "821DC6F8": "b9a3f41def11e36be5c5f7f8890c2b78ae2c1d33b3b2d7ef15332d57d43eba8c",
    "828D0DB0": "053cd1aa907604cdfc3d74ec815ad7b71b23bfe843c86dc409ba31d280129845",
}

# Effective read offsets in dcbt order. A hint must not read through a
# pointer, fault on a null next node, or affect any guest register.
PREFETCH = {
    "8228E770": [("r30", 0), ("r30", 128)],
    "822551F8": [("r30", 1137)],
    "8225D950": [("r25", 256), ("r25", 384)],
    # Prefetch the actual next link. A 256-byte offset can land one
    # cache line short when the object doesn't start on a line boundary.
    "822C89F0": [("r26", 308)],
    "828798A8": [("r29", i) for i in (0, 128, 256, 384)] + [("ctx.r11", i) for i in (512, 640)],
}

# Some integer/FP transfers use a private stack slot. Preserve the store
# (including its endian conversion), but forward the exact unsigned bits
# to an immediately following load. No calls, branches or other operations
# can intervene. Never match device accesses, heap pointers or partial reads.
HOT = set(code_layout.MAIN + code_layout.RENDER + code_layout.AUDIO)
REG = r"(?:(?:ctx\.|local_|block_)?[rf]\d+|temp)"
PAIR = re.compile(
    rf"^(\tREX_STORE_U(32|64)\(((?:ctx\.|local_)r1\.u32 \+ -?\d{{1,3}}), ({REG}\.u\2)\);\n"
    rf"(?:\t//[^\n\\]*\n)*\t{REG}\.u(?:32|64) = )REX_LOAD_U\2\(\3\);$", re.M)


def forward_stack(body):
    return PAIR.sub(r"\1\4;", body)


# The low virtual heaps have no physical aliases or device registers.
# Require both complete ranges to fit, including the untranslated tail.
COPY = """
extern "C" void Ra3CopyBlocks(void*, const void*, size_t);
static inline bool ra3_copy_prefix(uint8_t* base, uint32_t dst, uint32_t src,
                                   uint32_t length, uint32_t prefix) {
    if (dst < 0x10000 || src < 0x10000 ||
        uint64_t(dst) + length > 0x7F000000 || uint64_t(src) + length > 0x7F000000 ||
        (dst > src ? dst - src : src - dst) < length) return false;
    if (prefix >= 256 * 1024)
        Ra3CopyBlocks(base + dst, base + src, prefix);
    else
        __builtin_memcpy(base + dst, base + src, prefix);
    return true;
}
"""

# Every vector register written by the 1 KiB loop is overwritten by its
# final iteration. Retain that iteration plus any original 128-byte tail.
VECTOR = """
    if (local_r5.u32 >= 2048 && !(local_r5.u32 & 127) &&
        !((local_r3.u32 | local_r4.u32) & 15)) {
        const uint32_t prefix = (local_r5.u32 & ~1023u) - 1024;
        if (ra3_copy_prefix(base, local_r3.u32, local_r4.u32, local_r5.u32, prefix)) {
            local_r3.u64 += prefix;
            local_r4.u64 += prefix;
            local_r5.u64 -= prefix;
        }
    }
"""


def bulk(step):
    # At loop entry both pointers are predecremented. Keep the final block
    # for the scratch registers, condition flags and original tail dispatch.
    return f"""
    if (ctr.u32 >= 8) {{
        const uint32_t prefix = (ctr.u32 - 1) * 128;
        if (ra3_copy_prefix(base, local_r3.u32 + {step}u, local_r4.u32 + {step}u,
                            local_r5.u32, prefix)) {{
            local_r3.u32 += prefix;
            local_r4.u32 += prefix;
            ctr.u64 = 1;
        }}
    }}
"""


def vector_stores(body):
    # A partial vector store on the original CPU writes up to the next
    # alignment boundary. In a fully aligned 128-byte group, all eight
    # stores are complete. Reverse register byte order once per vector
    # instead of testing the boundary and writing a byte at a time.
    group = re.compile(r"(\t// stvlx128 .*?\n)(?=\t// addi r3,r3,128\n)", re.S)

    def replace(match):
        vectors = re.findall(r"REX_STORE_U8\(ea \+ i, (\w+)\.u8\[15 - i\]\);", match[1])
        if len(vectors) != 8:
            raise ValueError("Incomplete vector copy group")
        stores = "".join(f"\t\tra3_vector_store(base + local_r3.u32 + {16*i}, {v}.u8);\n"
                         for i, v in enumerate(vectors))
        return ("\tif (!(local_r3.u32 & 15) && local_r3.u32 >= 0x10000 && "
                "local_r3.u32 <= 0x7effff80) {\n" + stores +
                "\t} else {\n" + match[1] + "\t}\n")
    result, count = group.subn(replace, body)
    if count != 9:
        raise ValueError("Unexpected number of vector copy groups")
    return result


STORE = """
#include <arm_neon.h>
static inline void ra3_vector_store(uint8_t* dst, const uint8_t* reg) {
    const auto reversed = vrev64q_u8(vld1q_u8(reg));
    vst1q_u8(dst, vextq_u8(reversed, reversed, 8));
}
"""


def list_scratch(body):
    # The prefetch offset is already immediate. Both branches overwrite
    # its scratch register before any observer. The following flag is only
    # live at the direct call, and the callback overwrites the selector.
    head, loop = body.split("loc_822C8BEC:")
    loop = loop.replace("\tctx.r11.s64 = 256;\n", "", 1)
    loop = loop.replace("\t\tctx.r11 = block_r11;\n\t}\n\tcr0.compare<int32_t>(ctx.r11.s32, 0, xer);",
                        "\t\tcr0.compare<int32_t>(block_r11.s32, 0, xer);\n\t}", 1)
    loop = loop.replace("\t__imp__sub_82238D98(ctx, base);",
                        "\tctx.r11.u64 = 8;\n\t__imp__sub_82238D98(ctx, base);", 1)
    # All rejected nodes branch directly to C88, all accepted nodes enter
    # through C84. Bypass the temporary selector and its immediate retest.
    begin, selector = loop.split("loc_822C8C84:")
    _, callback = selector.split("if (cr0.eq) goto loc_822C8CC4;")
    return (head + "loc_822C8BEC:" + begin + "loc_822C8C84:" + callback +
            "\nloc_822C8C88:\n\tctx.r11.u64 = 0;\n\tgoto loc_822C8CC4;")


def probe_table(body):
    # Both translations use the same 32-bit key equality test. Keep their
    # original setup, including the divisor trap and the ABI-visible loads.
    # Compare in memory byte order, converting only the final visited key.
    # Empty buckets must leave r6 (including its high half) untouched.
    prefix = body[:body.index("\n\tauto local_r1 = ctx.r1;")]
    return prefix + """
    const uint32_t key = ctx.r11.u32, count = ctx.r9.u32;
    const uint32_t offset = (count ? key % count : key) << 2;
    const uint64_t bucket = ctx.r8.u64 + offset;
    uint32_t node = REX_LOAD_U32(uint32_t(bucket));
    if (node) {
        const uint32_t target = __builtin_bswap32(key);
        uint32_t raw;
        do {
            raw = __builtin_bswap32(REX_LOAD_U32(node));
            if (raw == target) break;
            node = REX_LOAD_U32(node + 8u);
        } while (node);
        ctx.r6.u64 = __builtin_bswap32(raw);
    }
    // Preserve both stack stores and their order even if the output overlaps
    // the stack, query or sentinel. Forward the two words to the caller.
    const uint32_t slot = node ? uint32_t(bucket) : ctx.r8.u32 + (count << 2);
    const uint32_t sp = ctx.r1.u32, out = ctx.r3.u32;
    if (node) {
        REX_STORE_U32(sp - 16u, node);
        REX_STORE_U32(sp - 12u, slot);
    } else {
        REX_STORE_U32(sp - 12u, slot);
        node = REX_LOAD_U32(slot);
        REX_STORE_U32(sp - 16u, node);
    }
    REX_STORE_U32(out, node);
    REX_STORE_U32(out + 4u, slot);
    ctx.r7.u64 = bucket;
    ctx.r10.u64 = slot;
    ctx.r11.u64 = node;
    return;"""


def check_links(body):
    # No calls or stores between these two null checks. Their only
    # observable r10 result is zero on either early exit. The next load
    # overwrites it on success. Preserve short-circuiting and load order.
    first = body.index("\t// lwz r10,12(r11)")
    last = body.index("\t// lwz r10,8(r11)", first)
    return body[:first] + """\tif (!REX_LOAD_U32(ctx.r11.u32 + 12) || !REX_LOAD_U32(r29.u32)) {
        ctx.r10.u64 = 0;
        goto loc_821DC828;
    }
""" + body[last:]


def terrain_locals(body):
    # All paths start with scalar FP mode. No vector operation or guest
    # call can change it before the branches join or take the fallback.
    # Keep the entry check and every check at a callback return.
    mode = "\tctx.fpscr.disableFlushMode();\n"
    for label in ("822F7588", "822F76A8", "822F76E4", "822F78E4", "822F7930"):
        at = body.index(mode, body.index(f"\nloc_{label}:"))
        body = body[:at] + body[at+len(mode):]
    # Keep all original conversions and arithmetic. The callback boundaries
    # still commit and reload the entire live register set.
    return movie_simd.register_locals(body, r"\bctx\.([rf]\d+)\b")


def lower(name, body):
    if sha256(body.encode()).hexdigest() != WORKERS[name]:
        raise ValueError(f"Unexpected gameplay worker {name}")
    if name in PREFETCH:
        hints = iter(PREFETCH[name])

        def emit(match):
            reg, offset = next(hints)
            return match[0] + f"\n\t__builtin_prefetch(base + uint32_t({reg}.u32 + {offset}u), 0, 3);"
        body, count = re.subn(r"^\t// dcbt r\d+,r\d+$", emit, body, flags=re.M)
        if count != len(PREFETCH[name]):
            raise ValueError("Unexpected number of cache hints")
    if name == "822C89F0":
        return list_scratch(body)
    if name == "821DC6F8":
        return check_links(body)
    if name in ("821E31E8", "823005A0"):
        return probe_table(body)
    if name == "822F7540":
        return terrain_locals(body)
    if name in ("828798A8", "828D0DB0", "821F9738"):
        # Keep integer scratch state local. Caching the vector registers
        # changed NaN sign and payload propagation in the constraint solver.
        # Leave all FP/vector state in place and flush before each call.
        return movie_simd.register_locals(body, r"\bctx\.(r\d+)\b")
    if name == "821D38B0":
        return vector_stores(body).replace("loc_821D38D4:", VECTOR + "loc_821D38D4:")
    if name == "8281C940":
        for label, step in (("loc_8281CADC:", 8), ("loc_8281CC5C:", 4), ("loc_8281CD64:", 1)):
            body = body.replace(label, bulk(step) + label)
    return body


def prepare(gen, files, folder, tuned):
    seen = Counter()
    forwarded = 0

    def transform(match):
        nonlocal forwarded
        name, body = match[2], match[3]
        if name in WORKERS:
            seen[name] += 1
            body = lower(name, body)
        if name in HOT:
            result = forward_stack(body)
            forwarded += body.count("REX_LOAD_") - result.count("REX_LOAD_")
            body = result
        if body == match[3]:
            return match[0]
        return match[1] + body

    for name in files:
        if not name.startswith("ra3_recomp."):
            continue
        original = tuned.get(name, gen / name).read_text(encoding="utf-8")
        code = leaf_locals.ENTRY.sub(transform, original)
        if code == original:
            continue
        if "ra3_copy_prefix(" in code:
            code = COPY + code
        if "ra3_vector_store(" in code:
            code = STORE + code
        tuned[name] = folder / ("cpu-" + name)
        tuned[name].write_text(code, encoding="utf-8", newline="\n")
    if seen != Counter(WORKERS.keys()):
        raise ValueError(f"Missing or duplicate gameplay workers: {seen}")
    print(f"Optimized {len(seen)} verified gameplay routines and forwarded {forwarded} stack reads.", flush=True)
