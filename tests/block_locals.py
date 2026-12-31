"""Cache repeated integer register accesses inside straight-line guest code."""
from collections import Counter
import re


# Only recognize the translator's plain integer operations. Unknown syntax,
# FP operations, labels and calls end a run before they can observe the context.
FIELD = r"(?:(?:ctx\.)?r\d+|ctr|temp)\.[su](?:8|16|32|64)"
VALUE = rf"(?:{FIELD}|ctx\.lr|xer\.ca|ea)"
INTEGER = r"u?int(?:8|16|32|64)_t"
WIDTH = r"(?:8|16|32|64)"
EXPR = (rf"(?:{VALUE}|(?:0x[\da-fA-F]+|\d+)[uUlL]*|[-+*/%<>=! ~()^&,|?:]"
        rf"|(?:REX_LOAD_U{WIDTH}|__builtin_(?:rotateleft|bswap)(?:16|32|64)"
        rf"|__builtin_clz|{INTEGER}|static_cast<{INTEGER}>)\()++")
STATEMENT = re.compile(rf"\t(?:{VALUE} = |cr\d+\.compare<{INTEGER}>\(|REX_STORE_U{WIDTH}\(){EXPR};")
REG = re.compile(r"\bctx\.(r\d+)\b")
WRITE = re.compile(r"^\tctx\.(r\d+)\.[su]64 = ", re.M)


def cache_run(lines):
    text = "".join(lines)
    if len(lines) < 2 or text.count("ctx.r") < 2:
        return text
    # Guest memory and the host context are separate. Never assume two
    # guest pointers are disjoint, or change the sequence of guest accesses.
    uses = Counter(REG.findall(text))
    regs = [r for r in dict.fromkeys(WRITE.findall(text)) if uses[r] > 1]
    if not regs:
        return text
    init = "".join(f"\t\tauto block_{r} = ctx.{r};\n" for r in regs)
    save = "".join(f"\t\tctx.{r} = block_{r};\n" for r in regs)
    local = REG.sub(lambda m: "block_" + m[1] if m[1] in regs else m[0], text)
    return "\t{\n" + init + local + save + "\t}\n"


def lower(body):
    # Leave leaf, movie and mixer transformations to their own passes. Accept
    # only flat functions with complete statements and one entry per line.
    if (body.count("ctx.") < 12 or ("__imp__" not in body and "REX_CALL" not in body)
            or any(word in body for word in ("local_", "block_r", "atomic", "asm", "trap", "\\", "#"))):
        return body
    first, sep, rest = body.partition("\n")
    if first.strip() != "{" or rest.count("REX_FUNC_PROLOGUE();") != 1:
        return body
    out = [first + sep]
    run = []
    for line in rest.splitlines(keepends=True):
        code = line.rstrip()
        if code.startswith("\t//"):
            run.append(line)
            continue
        if code and not code.endswith((";", ":")):
            return body
        if STATEMENT.fullmatch(code):
            run.append(line)
        else:
            out.append(cache_run(run))
            run.clear()
            out.append(line)
    # Unexpected fall-through is left to the original translator.
    return body if run else "".join(out)
