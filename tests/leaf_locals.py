"""Keep integer and vector registers local in call-free integer routines."""
import re

import block_locals
import mixer_locals
import movie_simd


ENTRY = re.compile(r"(DEFINE_REX_FUNC\(sub_([A-F0-9]{8})\))([^\n]*\n.*?)(?=\n\})", re.S)
REGISTER = r"\bctx\.([rv]\d+)\b"
CONDITIONAL = re.compile(r"^([ \t]*if \((?:!?cr\d+\.(?:lt|gt|eq|so)|ctr\.u32 == 0)\)) return;$", re.M)
OTHER_MACRO = re.compile(r"\bREX_(?!(?:FUNC_PROLOGUE|RAW_ADDR|(?:LOAD|STORE)_U(?:8|16|32|64))\b)")
UNSAFE = re.compile(r"\bctx\b(?!\.(?:[rv]\d+|lr)\b)|\.f(?:32|64)\b|__builtin_trap|atomic|compare_exchange|asm")
DIVISOR_GUARD = re.compile(
    r"^\tif \(ctx\.(r\d+)\.s32 == 0 \|\| ctx\.\1\.u32 < 0u\) ppc_trap\(ctx, base, 0\);$", re.M)


def lower(body):
    # The host context is separate from guest memory. Only delay register
    # writes across ordinary guest loads/stores. A call, trap, atomic or MMIO
    # operation could observe the context, so leave the entire function alone.
    # Keeping intermediates live across an FP mode change can affect denormals
    # and NaN payloads. Exclude all FP and control-register operations.
    if (body.count("ctx.") < 20 or "__imp__" in body or OTHER_MACRO.search(body)
            or body.count("{") != body.count("}") + 1
            or not re.search(r"(?:\n[ \t]*return;|\n[ \t]*goto loc_[A-F0-9]+;)\Z", body)):
        return body
    # Several busy table lookups validate the divisor before the first loop.
    # Keep the entire entry path and trap on the real context. Only cache the
    # suffix when no branch can skip its initialization or repeat the trap.
    after = None
    if "ppc_trap" in body:
        guard = DIVISOR_GUARD.search(body)
        if not guard or body.count("ppc_trap") != 1:
            return body
        entry = body[:guard.start()]
        prelude = entry.lstrip().removeprefix("{").replace("{};", ";")
        if ("REX_FUNC_PROLOGUE();" not in entry or re.search(r"goto|loc_|return|[{}:]", prelude)
                or UNSAFE.search(entry) or UNSAFE.search(body[guard.end():])):
            return body
        after = guard[0]
    elif UNSAFE.search(body):
        return body
    # Conditional early exits need the same writeback as the final return.
    # An unrecognized exit or calls hidden in a different translation must
    # never leave a partially rewritten routine.
    expanded = CONDITIONAL.sub(r"\1 {\n\t\treturn;\n\t}", body)
    try:
        return movie_simd.register_locals(expanded, REGISTER, after=after)
    except ValueError:
        return body


def prepare(gen, files, folder, tuned, *, blocks=False):
    count = block_count = 0

    def replace(match):
        nonlocal count, block_count
        address, body = match[2], match[3]
        if address in movie_simd.WORKERS or address in mixer_locals.WORKERS:
            return match[0]
        result = lower(body)
        count += result != body
        if blocks and result == body:
            result = block_locals.lower(body)
            block_count += result != body
        return match[1] + result

    for name in files:
        if not name.startswith("ra3_recomp."):
            continue
        original = tuned.get(name, gen / name).read_text(encoding="utf-8")
        result = ENTRY.sub(replace, original)
        if result != original:
            tuned[name] = folder / ("leaf-" + name)
            tuned[name].write_text(result, encoding="utf-8", newline="\n")
    print(f"Cached registers in {count} leaf functions.", flush=True)
    if blocks:
        print(f"Cached integer registers between calls in {block_count} functions.", flush=True)
    return count + block_count
