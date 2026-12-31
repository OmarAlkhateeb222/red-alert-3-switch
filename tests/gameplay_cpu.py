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
    "82236FB0": "cb3614e0b7c5adc35990905f038f0ee3a47164d8871c07e4d56f12af419c08a6",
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
    "8253C5F8": "5f9b2e80adc11e1d2c57d95bafb6148452c3d1f385ebd84c7a02fa365d909324",
    "82266DC0": "8388d5b2f67a510a37f4136d01b22d491c71a422e3a086af8654377afcf421f7",
    "8252ED90": "addabb871257fb653ae35f67cfb9878e6f69e0192bdba465b1ce523afbffe427",
    "82412FD0": "f86c698c26d2cae0eeed6ff7f309f88326b0b435b2764e25d9b23b8f22254dd6",
    "8237F280": "9b9b6cee92d075836b4a82c97c75be3dda72023484d7b22ab0135f2fe9ca336c",
    "823869F8": "0907f5fa123177869879ddce9157a628aac2c9bae2561022cb3759cf02a71c88",
    "827DF508": "8304ba0d29c066055e049addbad5a1008f2865f3aa2aa31b566948ed80512c5a",
    "824B62F8": "246fa207fa1187c310c0c9c84c999852e85d24072762e95ad53932f28b94723c",
    "822854F8": "8ab19cf1545ec392b019041ae0ff251e9d17e8d06da846b884466e314afa0f0c",
    "823830E0": "0c4b5be09c849300ac390b6f3764c8664391120100d10b477a6e9407b3586ead",
    "82412FA0": "1d2ff615086863457970edd833e4af538177ad1b20b5aec4cd3aa0e43a46e2ce",
    "828D0710": "9b1a618bfdea29e205fc6d1685ed56276fd8917a204b801721c6da6fab221cc9",
    "828D03E0": "834ea70dc37339b74fa080b96c8a39c52179e8600417f26ae0b71acb0dceb9b2",
    "827DF558": "868c1c0b3834074f17f64e9c569e9cd01f8c7325c3e8ba9c4cf4150656a70e45",
    "82218F10": "06369415f920b746d1d912989a842c6c1eab73307a5e6674c9713128b417dc71",
    "82546AD8": "b01fb9a195972c69ed585d0dec88a746fd6733646306620cb6d88ba3d5ec437c",
    "82532020": "86ec0214f0a5677fc5a441fd6638bc04b2add6df0915d7b7e7a8a28cacafbc28",
    "825444E0": "0ec2d121189f9bbebff8faf1844c8ffec5a396889ff7811260c3f6dc1471ff8f",
    "827DEF40": "d7710bcda57bec796f39755404098456756edc495e175866b233ce601717eb28",
    "827DFBA0": "0116e0479dcecf0d217ac488a7c51df2a6c30cb282249d241289f9347940eebe",
    "82534D50": "83f9027697eeddafa8c5151d8a9e1311781e622ff391fadcb56af437ae9404c0",
    "82539D80": "08cc0dfd6f52c8ece3ebcb7f25e3b0a2e85f1fc8db7df177d44f33267375032d",
    "82534418": "9aa6d4914cc59b79c6394cc86766653759162550440b696a3e50f14a4a376b6e",
    "823CE998": "737f3bf6efab10e4bdffd7de9187cb36339ec90ca62c5871272c3dd879103989",
    "827E0C08": "0d7b274269f8f2e22851f75ddb23cbd637c2133763dec5e6966c13bf83bf36af",
    "827E0CD0": "68daf1a4b75cac51722fdf2db24e71d3d2a43153398f984452e1b68d0640e492",
    "827DEFA0": "ad1d5a61b1c2d73b4ce765311c8f766b3c3cf22151182c17f43f887b01f52ddf",
    "827DFE88": "7bec1f6e78ac26d5cc9c3d6b533804381e1cbfa4b8dac3c03ac4c5793b0415aa",
    "827DFF88": "66843158832fe89f6e526bcf6b659814364dcd3500671699feb544eb9f788d5c",
}

# Direct calls in frequently sampled grid, geometry and unit checks.
# These helpers land in different translation units. Bring only verified
# bodies into each caller, leaving the public dispatch entries untouched.
INLINE = {
    "8253C5F8": ("82266DC0",),
    "82266DC0": ("8252ED90",),
    "82412FD0": ("8237F280", "823869F8", "827DF508"),
    "822854F8": ("8237F280", "823869F8", "823830E0", "82412FA0"),
    "828D0710": ("828D03E0",),
    "82546AD8": ("82218F10", "82532020"),
    "82218F10": ("8252ED90",),
    "825444E0": ("823005A0",),
    "827DFBA0": ("827DEF40",),
    "82539D80": ("82534D50",),
    "82534418": ("82266DC0", "823CE998"),
    "827E0C08": ("827DEFA0", "827DFE88"),
    "827E0CD0": ("827DEFA0", "827DFF88"),
}
SCALAR_CALLERS = {"827DFBA0", "82539D80"}
SCALAR_MODE = "\tctx.fpscr.disableFlushMode();\n"


def scalar_pair(name, body, call, worker):
    # Both digest-checked callers have one exit. Their helper can return
    # early, but no other guest function can observe intermediate registers.
    if body.count("return;") != 1 or not body.endswith("\treturn;"):
        raise ValueError("Expected one final scalar return")
    if name == "82539D80":
        # Scalar mode is selected before entering the segment loop, even on
        # the zero-length path. No vector instructions occur in the loop.
        head, tail = body.split("loc_82539EB4:")
        if SCALAR_MODE not in head or call not in tail:
            raise ValueError("Expected scalar mode before the segment loop")
        body = head + "loc_82539EB4:" + tail.replace(SCALAR_MODE, "")
        worker = worker.replace(SCALAR_MODE, "")
    else:
        # Both branches of the height lookup already select scalar mode.
        if worker.count(SCALAR_MODE) != 2 or SCALAR_MODE in body.partition(call)[0]:
            raise ValueError("Expected both height paths to select scalar mode")
        body = body.replace(SCALAR_MODE, "")
    merged = body.replace(call, "[&]() __attribute__((always_inline))" + worker + "\n\t}();")
    if any(token in merged for token in ("__imp__", "REX_CALL", "ppc_trap", "enableFlushMode")):
        raise ValueError("Unexpected call or mode switch in scalar pair")
    reg = re.compile(r"\bctx\.([rf]\d+)\b")
    regs = sorted(set(reg.findall(merged)))
    init = "".join(f"\n\tauto pair_{r} = ctx.{r};" for r in regs)
    save = "".join(f"\tctx.{r} = pair_{r};\n" for r in regs)
    entry = "REX_FUNC_PROLOGUE();"
    merged = reg.sub(r"pair_\1", merged).replace(entry, entry + init, 1)
    return merged.removesuffix("\treturn;") + save + "\treturn;"


def inline_calls(name, bodies):
    body = bodies[name]
    for callee in INLINE.get(name, ()):
        call = f"__imp__sub_{callee}(ctx, base);"
        if body.count(call) != 1:
            raise ValueError(f"Unexpected direct call from {name} to {callee}")
        # A separate scope preserves local labels, early returns and stack
        # stores. Never fold a weak, hooked or indirect dispatch.
        worker = inline_calls(callee, bodies)
        if name in SCALAR_CALLERS:
            return scalar_pair(name, body, call, worker)
        body = body.replace(call, "[](PPCContext& __restrict ctx, uint8_t* base) "
                            "__attribute__((always_inline))" + worker + "\n\t}(ctx, base);")
    return body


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
    else if (prefix)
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
    # Both pointers are predecremented. Keep the worker's original prefix.
    # The byte and word loops overwrite their scratch registers every four
    # elements. Execute their last group and the original tail dispatch.
    if step in (1, 4):
        skip = 128 - 4 * step
        inner = "8281CD68" if step == 1 else "8281CC60"
        return f"""
    {{
        const uint32_t prefix = (ctr.u32 - 1) * 128;
        const uint32_t src = local_r4.u32 + {step}u;
        const uint32_t dst = local_r3.u32 + {step}u;
        if (ra3_copy_prefix(base, dst, src, local_r5.u32, prefix)) {{
            __builtin_memcpy(base + dst + prefix, base + src + prefix, {skip});
            local_r3.u32 += prefix + {skip};
            local_r4.u32 += prefix + {skip};
            ctr.u64 = 1;
            local_r6.u64 = 1;
            goto loc_{inner};
        }}
    }}
"""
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


# The alignment and tail loops both increment before copying. Retain the
# last iteration to produce the exact final byte, counters and pointers.
BYTE_RUN = """
    if (ctr.u32 >= 16 && ra3_copy_prefix(base, local_r3.u32 + 1u, local_r4.u32 + 1u,
                                         ctr.u32, ctr.u32 - 1)) {
        local_r3.u32 += ctr.u32 - 1;
        local_r4.u32 += ctr.u32 - 1;
        ctr.u64 = 1;
    }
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
        partial = "".join(f"\t\tra3_partial_store(base, local_r3.u32 + {16*i}u, vld1q_u8({v}.u8));\n"
                          for i, v in enumerate(vectors))
        return ("\tif (!(local_r3.u32 & 15) && local_r3.u32 >= 0x10000 && "
                "local_r3.u32 <= 0x7effff80) {\n" + stores +
                "\t} else {\n" + partial + "\t}\n")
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

// Partial stores leave a gap before the next vector. Never read or replace
// the bytes in that gap. Keep byte-wide accesses outside the low heaps.
static __attribute__((noinline)) void ra3_partial_store(uint8_t* base, uint32_t ea, uint8x16_t reg) {
    const unsigned n = 16 - (ea & 15u);
    const auto rev = vrev64q_u8(reg);
    const auto value = vextq_u8(rev, rev, 8);
    if (ea >= 0x10000 && ea < 0x7F000000) {
        __builtin_memcpy(base + ea, &value, n);
    } else {
        const auto* src = reinterpret_cast<const uint8_t*>(&value);
        for (unsigned i = 0; i < n; ++i) REX_STORE_U8(ea + i, src[i]);
    }
}
"""


def masked_callbacks(body):
    # Keep the cursor local. The next iteration replaces r10 and r11 before
    # any observer. Reload the mask and object after each possible callback,
    # including the second read of an active slot after checking its sentinel.
    for start, resume, end, offset in (("82236FEC", "82237010", "82237028", 548),
                                       ("82237050", "82237074", "8223708C", 564)):
        first = body.index(f"loc_{start}:")
        last = body.index(f"loc_{end}:", first)
        body = body[:first] + f"""
    {{
        uint32_t slot = r30.u32;
        do {{
            const uint32_t mask = REX_LOAD_U32(r29.u32 + {offset});
            const uint32_t active = REX_LOAD_U8(mask + r31.u32);
            if (active) {{
                const uint32_t object = REX_LOAD_U32(slot);
                const uint32_t table = REX_LOAD_U32(object);
                const uint32_t target = REX_LOAD_U32(table + 48u);
                ctx.r10.u64 = active;
                ctx.r3.u64 = object;
                ctx.r11.u64 = target;
                ctx.lr = 0x{resume};
                REX_CALL_INDIRECT_FUNC(target);
            }}
            ++r31.u64;
            slot += 4;
        }} while (REX_LOAD_U32(slot));
        ctx.r10.u64 = 0;
    }}
""" + body[last:]
    # The next callback replaces r11 with its target. Only the terminating
    # comparison needs to publish the current end pointer to the context.
    first = body.index("loc_822370FC:")
    last = body.index("loc_82237108:", first)
    return body[:first] + """loc_822370FC:
    if (r31.u32 != REX_LOAD_U32(r29.u32 + 484)) goto loc_822370E4;
    ctx.r11.u64 = r31.u32;
""" + body[last:]


def list_scratch(body):
    # With neither a forced node nor a rectangle, no per-node filter is
    # necessary. Snapshot the next link before the callback, but read the
    # next node's flags and the current callback target only on arrival.
    head, loop = body.split("loc_822C8BEC:")
    head += """
    if (!r27.u32 && !r28.u32) {
        uint32_t node = r31.u32;
        do {
            const uint32_t next = REX_LOAD_U32(node + 308u);
            __builtin_prefetch(base + uint32_t(next + 308u), 0, 3);
            if (REX_LOAD_U8(node + 316u) & 8) {
                const uint32_t table = REX_LOAD_U32(r25.u32);
                const uint32_t target = REX_LOAD_U32(table);
                ctx.r4.u64 = node;
                ctx.r3.u64 = r25.u64;
                ctx.r11.u64 = target;
                ctx.lr = 0x822C8CA8;
                REX_CALL_INDIRECT_FUNC(target);
                if (!ctx.r3.u32) ++r24.u64;
                else if (ctx.r3.u32 == 1) r24.u64 = 1;
            } else ctx.r11.u64 = 0;
            node = next;
        } while (node);
        goto loc_822C8CD8;
    }
"""
    # The prefetch offset is already immediate. Both branches overwrite
    # its scratch register before any observer.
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
    # Keep the query in memory byte order. The normal return overwrites
    # r11, but the divisor trap must still see the original guest key.
    # Empty buckets must leave r6 (including its high half) untouched.
    prefix = body[:body.index("\t// lwz r9,8(r4)")]
    return prefix + """
    const uint32_t count = REX_LOAD_U32(ctx.r4.u32 + 8);
    const uint32_t target = __builtin_bswap32(REX_LOAD_U32(ctx.r5.u32));
    const uint32_t table = REX_LOAD_U32(ctx.r4.u32 + 4);
    const uint32_t key = __builtin_bswap32(target);
    ctx.r9.u64 = count;
    ctx.r8.u64 = table;
    if (!count) [[unlikely]] {
        ctx.r11.u64 = key;
        ppc_trap(ctx, base, 0);
    }
    const uint32_t offset = (count ? key % count : key) << 2;
    const uint64_t bucket = uint64_t(table) + offset;
    uint32_t node = REX_LOAD_U32(uint32_t(bucket));
    if (node) {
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
    const uint32_t slot = node ? uint32_t(bucket) : table + (count << 2);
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


def scan_locals(body):
    # This single-entry, fallthrough loop has no guest calls or stores.
    # Keep the running counts and cursor in host registers until the last
    # item. All indirect dispatches are downstream of the writeback.
    start = body.index("loc_827DF5C0:")
    end = body.index("\n", body.index("goto loc_827DF5C0;"))
    loop = body[start:end]
    regs = sorted(set(re.findall(r"\bctx\.(r\d+)\b", loop)))
    init = "".join(f"\t\tauto scan_{r} = ctx.{r};\n" for r in regs)
    save = "".join(f"\t\tctx.{r} = scan_{r};\n" for r in regs)
    loop = re.sub(r"\bctx\.(r\d+)\b", r"scan_\1", loop)
    return body[:start] + "\t{\n" + init + loop + "\n" + save + "\t}" + body[end:]


def active_bits(body, start, resume, end):
    # The original zero guard dominates the loop. Visit set bits in
    # ascending order, preserving the mask snapshot for this cell and
    # reloading the grid pointer for each dispatch. The last set bit
    # always made the last call, so its returned r11 stays observable.
    head, tail = body.split(f"loc_{start}:")
    loop, rest = tail.split(f"loc_{end}:")
    call = loop[loop.index("\tctx.r5.u64 = r28.u64;"):loop.index(f"loc_{resume}:")]
    return (head + "\twhile (r30.u32) {\n"
            "\t\tr28.u64 = __builtin_ctz(r30.u32);\n"
            "\t\tctx.r11.u64 = 1;\n" + call +
            "\t\tr30.u64 = r30.u32 & (r30.u32 - 1u);\n"
            "\t}\n" + f"loc_{end}:" + rest)


def lower(name, body):
    if sha256(body.encode()).hexdigest() != WORKERS[name]:
        raise ValueError(f"Unexpected gameplay worker {name}")
    if name == "82236FB0":
        return masked_callbacks(body)
    if name == "827DF558":
        return scan_locals(body)
    if name == "827E0C08":
        return active_bits(body, "827E0C8C", "827E0CA4", "827E0CB0")
    if name == "827E0CD0":
        return active_bits(body, "827E0D54", "827E0D6C", "827E0D78")
    if name == "82534418":
        # Each branch stores the two sign-extended coordinates in turn.
        # Keep those stores and forward their bits across the conversion
        # instructions. Preserve all FP mode checks following a guest call.
        body = body.replace("ctx.f0.u64 = REX_LOAD_U64(ctx.r1.u32 + 80);",
                            "ctx.f0.s64 = ctx.r6.s32;")
        body = body.replace("ctx.f13.u64 = REX_LOAD_U64(ctx.r1.u32 + 80);",
                            "ctx.f13.u64 = ctx.r9.u64;")
        start = body.index("loc_8253447C:")
        end = body.index("__imp__sub_82266DC0(ctx, base);", start)
        return body[:start] + body[start:end].replace(SCALAR_MODE, "") + body[end:]
    if name == "82534D50":
        # The standalone entry still needs its first scalar mode check.
        head, _, tail = body.rpartition(SCALAR_MODE)
        body = head + tail
        return movie_simd.register_locals(body, r"\bctx\.([rf]\d+)\b")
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
    if name in ("828798A8", "828D0DB0", "821F9738", "828D0710"):
        # Keep integer scratch state local. Caching the vector registers
        # changed NaN sign and payload propagation in the constraint solver.
        # Leave all FP/vector state in place and flush before each call.
        return movie_simd.register_locals(body, r"\bctx\.(r\d+)\b")
    if name == "821D38B0":
        return vector_stores(body).replace("loc_821D38D4:", VECTOR + "loc_821D38D4:")
    if name == "8281C940":
        for label, step in (("loc_8281CADC:", 8), ("loc_8281CC5C:", 4), ("loc_8281CD64:", 1)):
            body = body.replace(label, bulk(step) + label)
        for label in ("loc_8281CCD8:", "loc_8281CD08:"):
            body = body.replace(label, BYTE_RUN + label)
    return body


def prepare(gen, files, folder, tuned):
    seen = Counter()
    forwarded = 0
    bodies, callers = {}, {}

    def transform(match):
        nonlocal forwarded, has_callers
        name, body = match[2], match[3]
        if name in WORKERS:
            seen[name] += 1
            body = lower(name, body)
        if name in HOT:
            result = forward_stack(body)
            forwarded += body.count("REX_LOAD_") - result.count("REX_LOAD_")
            body = result
        if name in WORKERS:
            bodies[name] = body
        if name in INLINE:
            has_callers = True
            # Match the SDK header's optimization level so GCC can inline
            # floating-point condition checks inside the loop.
            if name in SCALAR_CALLERS or name == "82534418":
                return match[1] + body
        if name in INLINE or name in ("821E31E8", "823005A0", "824B62F8", "827DF558", "827DEF40"):
            return (f'REX_EXTERN(__imp__sub_{name}) __attribute__((optimize("O2")));\n'
                    + match[1] + body)
        return match[0] if body == match[3] else match[1] + body

    def expand(match):
        name = match[2]
        if name not in INLINE:
            return match[0]
        body = inline_calls(name, bodies)
        # Each shard's generated header only declares its own dependencies.
        # Declare any remaining out-of-line calls brought in from other shards.
        def calls(text):
            return set(re.findall(r"__imp__sub_[0-9A-F]{8}(?=\(ctx, base\);)", text))
        extra = sorted(calls(body) - calls(match[3]))
        return "".join(f"REX_EXTERN({symbol});\n" for symbol in extra) + match[1] + body

    for unit in files:
        if not unit.startswith("ra3_recomp."):
            continue
        original = tuned.get(unit, gen / unit).read_text(encoding="utf-8")
        has_callers = False
        code = leaf_locals.ENTRY.sub(transform, original)
        if code == original and not has_callers:
            continue
        if "ra3_copy_prefix(" in code:
            code = COPY + code
        if "ra3_vector_store(" in code:
            code = STORE + code
        tuned[unit] = folder / ("cpu-" + unit)
        if has_callers:
            callers[unit] = code
        else:
            tuned[unit].write_text(code, encoding="utf-8", newline="\n")
    if seen != Counter(WORKERS.keys()):
        raise ValueError(f"Missing or duplicate gameplay workers: {seen}")
    # Wait for all callees to pass their digest check, in any shard order.
    for name, code in callers.items():
        tuned[name].write_text(leaf_locals.ENTRY.sub(expand, code), encoding="utf-8", newline="\n")
    print(f"Optimized {len(seen)} verified gameplay routines and forwarded {forwarded} stack reads.", flush=True)
