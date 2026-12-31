"""Specialize only the profiled EN/ES VP6 block jobs in private compiler inputs."""
from collections import Counter
from hashlib import sha256
import re

# Worker and exact generated body. Recheck new translations before using
# register lifetimes or matching instructions by the original VMX comments.
WORKERS = {
    "82985360": "3888437d98f8762914fafe42afce899258b105ddc40407e0dc20eb3de8c7a960",
    "82985410": "82873314ac4158ff375eb55f9231699d86fe2b491687c01147129ef9f069081c",
    "82985530": "721d7b8ae514913a8ff360d046bc29f00b150e484233d23dc8876c9a3831f415",
    "82986448": "132311e39f9701d67c1349a6c244cbe58514d671ccc95b9723b88b19eb8ed327",
    "829865C8": "f8b87926b33cd3522a9515eff67fb7bfdf32904be02c52ab57670f7ac5f81f14",
    "82986820": "370fb0358ed8fa1654cccf96c049be4317a5365bac4e0b7072f41c0b87b844b6",
    "829869E8": "a2ed30e3be393efd6d624fb1a65a3bd1b0c26547f5cf4389bfc691973465e0f5",
    "82986FB8": "6f0e79032b37f9f3b9cd4bf58d2285d084ba7a678fc911d8bf59c1a4f6254944",
    "82986C28": "1d323f4f82ddc9d3427654d7fa3ab65acd689478f8c9e5c74d6e2c7dfb2d12c5",
    "82986CE0": "24fe1b7806a02993083c2aa27e3476db7465de77a08d24393354e9f742adde05",
    "82986DA8": "8106fe9e55e65caa4f2f49f08cf0ac84ab845633e5047cd2da84f2a2dcb3b2ca",
    "829895E8": "8218a4d4784a72ddf4b970f556209b1615a6da59576bf6e2340b9912694aa805",
}

OPS = ("vsraw128", "vaddsws", "vsubsws", "vcfpsxws128", "vcfpuxws128", "vcuxwfp128",
       "vpkuwus128", "vperm128", "vaddshs", "vpkshus128")
PATTERN = re.compile(r"// (" + "|".join(OPS) +
                     r") v(\d+),v(\d+),v?(\d+)(?:,v(\d+))?\n.*?(?=\n(?:\t//|loc_))", re.S)


def neon(match, local):
    op, dst, a, b, ctl = match.groups()

    def reg(i):
        return ("v" if i in local else "ctx.v") + i

    dst, a = reg(dst), reg(a)
    convert = op in ("vcfpsxws128", "vcfpuxws128", "vcuxwfp128")
    refs = {dst, a}
    if convert:
        if b != "0":
            raise ValueError("Scaled vector conversion")
    else:
        b = reg(b)
        refs.add(b)
    if ctl:
        ctl = reg(ctl)
        refs.add(ctl)
    if refs != set(re.findall(r"(?:ctx\.)?v\d+(?=\.)", match[0])):
        raise ValueError("Movie vector register mismatch")

    if op == "vperm128":
        # VMX selects the source with bit 4 and numbers bytes in reverse
        # order inside each input. Ignore the high three control bits.
        return (f"vst1q_u8({dst}.u8, vqtbl2q_u8(uint8x16x2_t{{{{vld1q_u8({a}.u8),vld1q_u8({b}.u8)}}}},"
                f"veorq_u8(vandq_u8(vld1q_u8({ctl}.u8),vdupq_n_u8(31)),vdupq_n_u8(15))));")
    if op == "vaddshs":
        return f"vst1q_s16({dst}.s16,vqaddq_s16(vld1q_s16({a}.s16),vld1q_s16({b}.s16)));"
    if op == "vpkshus128":
        return (f"vst1q_u8({dst}.u8,vcombine_u8(vqmovun_s16(vld1q_s16({b}.s16)),"
                f"vqmovun_s16(vld1q_s16({a}.s16))));")
    if op == "vpkuwus128":
        # Low half comes from the second operand in the host lane order.
        return (f"vst1q_u16({dst}.u16, vcombine_u16(vqmovn_u32(vld1q_u32({b}.u32)),"
                f"vqmovn_u32(vld1q_u32({a}.u32))));")
    if op == "vcuxwfp128":
        return (f"ctx.fpscr.enableFlushMode();\n\t"
                f"vst1q_f32({dst}.f32,vcvtq_f32_u32(vld1q_u32({a}.u32)));")
    if op == "vcfpuxws128":
        return f"vst1q_u32({dst}.u32,vcvtq_u32_f32(vld1q_f32({a}.f32)));"
    if op == "vcfpsxws128":
        expr = f"vcvtq_s32_f32(vld1q_f32({a}.f32))"
    else:
        lhs, rhs = f"vld1q_s32({a}.s32)", f"vld1q_s32({b}.s32)"
        if op == "vsraw128":
            expr = f"vshlq_s32({lhs},vnegq_s32(vandq_s32({rhs},vdupq_n_s32(31))))"
        else:
            instr = {"vaddsws": "vqaddq_s32", "vsubsws": "vqsubq_s32"}[op]
            expr = f"{instr}({lhs},{rhs})"
    return f"vst1q_s32({dst}.s32,{expr});"


def local_block(body, start, end, *, reconstruction=False):
    """Keep intermediate VMX registers local to a straight-line IDCT path."""
    begin = body.index(start) + len(start)
    finish = body.index(end, begin)
    block = body[begin:finish]
    if any(word in block for word in ("return;", "__imp__")) or (
            not reconstruction and ("goto " in block or "loc_" in block)):
        raise ValueError("Unexpected control flow in movie transform")
    registers = sorted(set(re.findall(r"ctx\.(v\d+)\b", block)))
    load = "".join(f"\n\tauto tmp_{v}=ctx.{v};" for v in registers)
    save = "".join(f"\n\tctx.{v}=tmp_{v};" for v in registers)
    block = re.sub(r"ctx\.(v\d+)\b", r"tmp_\1", block)
    return body[:begin] + "\n\t{" + load + block + save + "\n\t}\n" + body[finish:]


def reconstruct(body, address):
    """Each aligned eight-pixel row uses the same two VMX word lanes."""
    dst, step = {"829865C8": (3, 6), "82986820": (3, 5), "829869E8": (5, 6)}[address]
    body = local_block(body, "// mflr r12", "return;", reconstruction=True)
    marker = "3 - ((ea & 0xF) >> 2)"
    parts = body.split(marker)
    if len(parts)-1 != (32 if dst == 5 else 28):
        raise ValueError("Unexpected reconstruction store layout")
    # On a misaligned destination or a nonuniform stride preserve the exact
    # address-based lane selection. The common cases have no dynamic indexing.
    body = parts[0] + "".join(f"(lane==4 ? {marker} : lane-{i%2})" + tail
                             for i, tail in enumerate(parts[1:]))
    return f"""{{
        auto rows = [&]<unsigned lane>() {body};
        if ((ctx.r{dst}.u32 & 7u) || (ctx.r{step}.u32 & 15u)) rows.template operator()<4>();
        else if (ctx.r{dst}.u32 & 8u) rows.template operator()<1>();
        else rows.template operator()<3>();
    }}
    """


def interpolate(body, address):
    """Fuse the eight byte-to-pixel operations for a VP6 motion row."""
    label, left, right, dst, count = {
        "82986C28": ("loc_82986C78:", 11, 10, "ctx.r11", "ctx.r10"),
        "82986CE0": ("loc_82986D34:", 10, 9, "ctx.r9", "ctx.r10"),
        "82986DA8": ("loc_82986E64:", 11, 10, "r30", "ctx.r11"),
    }[address]
    vertical = address == "82986CE0"
    second = "ctx.r11.u32" if vertical else "ctx.r3.u32 + 1u"
    advance = "ctx.r11.u64 += ctx.r5.u64;" if vertical else ""
    if address == "82986C28":
        store = """
            auto storeFloats = [](uint8_t* p, uint16x4_t v) {
                vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(vcvtq_f32_u32(vmovl_u16(v)))));
            };
            storeFloats(out, vget_low_u16(row));
            storeFloats(out+16, vget_high_u16(row));
            ctx.r11.u64 += 32;"""
    else:
        store = f"""
            vst1q_u8(out, vrev16q_u8(vreinterpretq_u8_u16(row)));
            {dst}.u64 += 16;"""
    # Byte coefficients in eighths give exact binary fractions. The bias
    # and truncation in the original correspond to rounding up at half.
    # Run the final row normally to reproduce all live VMX and scalar state.
    prefix = f"""
    {{
        const float wb = ctx.v{right}.f32[0] * 8.f;
        if (wb >= 0.f && wb <= 8.f && wb == float(unsigned(wb)) &&
            ctx.v{left}.f32[0] == (8.f-wb)*.125f && {count}.u32 <= 16) {{
            const auto a = vdup_n_u8(8u-unsigned(wb)), b = vdup_n_u8(unsigned(wb));
            while ({count}.u32 > 1) {{
                auto x = vld1_u8((const uint8_t*)REX_RAW_ADDR(ctx.r3.u32));
                auto y = vld1_u8((const uint8_t*)REX_RAW_ADDR({second}));
                auto row = vrshrq_n_u16(vmlal_u8(vmull_u8(x,a),y,b),3);
                auto out = (uint8_t*)REX_RAW_ADDR({dst}.u32 & ~15u);
                {store}
                ctx.r3.u64 += ctx.r5.u64;
                {advance}
                --{count}.u64;
            }}
        }}
    }}
"""
    start = body.index(label)
    return body[:start] + prefix + body[start:]


def register_locals(body, pattern, *, after=None):
    """Keep guest registers local, synchronizing at every call and return."""
    # Guest byte loads/stores cannot alias the host CPU context. Make that
    # separation visible to GCC without assuming anything about the relative
    # addresses of the input, scratch space, coefficient tables and output.
    if body.count("REX_FUNC_PROLOGUE();") != 1 or (after and body.count(after) != 1):
        raise ValueError("Expected one register initialization point")
    prefix = ""
    if after:
        prefix, marker, body = body.partition(after)
        prefix += marker
    register = re.compile(pattern)
    registers = sorted(set(register.findall(body)))
    calls = re.compile(r"^[ \t]*__imp__sub_[0-9A-F]{8}\(ctx, base\);$", re.M)
    exits = re.compile(r"^[ \t]*return;$", re.M)
    if (not registers or not exits.search(body) or body.count("return") != len(exits.findall(body))
            or body.count("__imp__") != len(calls.findall(body)) or "REX_CALL" in body
            or re.search(r"\bctx\b(?!\.)", calls.sub("", body))):
        raise ValueError("Unexpected worker call boundary")
    init = "".join(f"\n\tauto local_{r} = ctx.{r};" for r in registers)
    save = "".join(f"\n\tctx.{r} = local_{r};" for r in registers)
    load = "".join(f"\n\tlocal_{r} = ctx.{r};" for r in registers)
    body = register.sub(r"local_\1", body)
    if after:
        prefix += init
    else:
        body = body.replace("REX_FUNC_PROLOGUE();", "REX_FUNC_PROLOGUE();" + init)
    body = calls.sub(lambda m: save + "\n\t" + m[0].strip() + load, body)
    return prefix + exits.sub(save + "\n\treturn;", body)


def scalar_locals(body):
    return register_locals(body, r"ctx\.(r(?:[3-9]|1[012]))\b")


def prepare(gen, files, folder):
    # Codegen can group identical functions into different numbered files.
    # Work in definition order if more than one worker lands in the same unit.
    pattern = re.compile(rb"DEFINE_REX_FUNC\(sub_(" + "|".join(WORKERS).encode() + rb")\)")
    seen = Counter()
    tuned = {}
    for name in files:
        data = (gen / name).read_bytes()
        matches = pattern.findall(data)
        if not matches:
            continue
        text = data.decode("utf-8").replace("\r\n", "\n")
        for match in matches:
            address = match.decode()
            seen[address] += 1
            text = lower(address, text)
        tuned[name] = folder / ("movie-neon-" + name)
        tuned[name].write_text(text, newline="\n")
    if seen != Counter(WORKERS.keys()):
        raise ValueError(f"Expected one definition of each movie worker, found {seen}")
    return tuned


def lower(address, text):
    digest = WORKERS[address]
    entry = f"DEFINE_REX_FUNC(sub_{address})"
    head, body = text.split(entry)
    body, separator, tail = body.partition("DEFINE_REX_FUNC")
    if sha256(body.encode()).hexdigest() != digest:
        raise ValueError(f"Unexpected movie translation for {address}, use the unmodified compiler path")
    local = set(re.findall(r"PPCVRegister v(\d+)\{", body))
    counts = Counter(m[1] for m in PATTERN.finditer(body))
    if sum(counts.values()) != sum(body.count("// " + op + " ") for op in OPS):
        raise ValueError("Incomplete movie instruction translation")
    body = PATTERN.sub(lambda m: neon(m, local), body)
    if address in ("82986C28", "82986CE0", "82986DA8"):
        body = interpolate(body, address)
        # The horizontal loop can also exit before processing the first row.
        body = body.replace("if (cr6.eq) return;", "if (cr6.eq) {\n\treturn;\n\t}")
    # The two short reconstruction jobs already keep their counters live.
    # Forcing local copies there costs extra instructions per decoded block.
    if address not in ("82986820", "829869E8"):
        body = scalar_locals(body)
    if address == "82986FB8":
        body = local_block(body, "if (cr6.gt) goto loc_82988660;", "// b 0x82989358")
        body = local_block(body, "loc_82988660:", "loc_82989358:")
    elif address in ("829865C8", "82986820", "829869E8"):
        # Both alignment branches converge before the common return. Retain
        # vector temporaries across all eight rows and commit them only once.
        body = reconstruct(body, address)
    print(f"Movie job {address}", dict(counts) if counts else "scalar", flush=True)
    # Keep the same strict floating point options and the rest of each unit
    # at its normal optimization level.
    return ("#include <arm_neon.h>\n" + head + '#pragma GCC push_options\n#pragma GCC optimize ("O3")\n'
            + entry + body + "\n#pragma GCC pop_options\n" + separator + tail)
