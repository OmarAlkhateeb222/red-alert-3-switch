"""Adapt ReXGlue disc disassembly to the pinned translator's block interface."""
import re

CF = re.compile(r"^/\*\s*(\d+)\.(\d)\s*\*/\s*(.*)$", re.MULTILINE)
LOOP = re.compile(r"(?:\((!?p0)\)\s+)?(loop|endloop) i(\d+), L(\d+)")


def loop_info(text):
    info = {}
    stack = []
    for a, b, line in CF.findall(text):
        line = line.partition("//")[0].strip()
        if "loop" not in line:
            continue
        m = LOOP.fullmatch(line)
        if not m or int(m[3]) >= 32:
            raise ValueError("Unsupported loop: " + line)
        index = 2*int(a)+int(b)
        if m[2] == "loop":
            if m[1] or len(stack) >= 4:
                raise ValueError("Invalid loop start")
            stack.append((index, m[3], int(m[4])))
        else:
            if not stack or stack.pop() != (int(m[4])-1, m[3], index+1):
                raise ValueError("Non-structured loop")
            info[index] = m[1]
    if stack:
        raise ValueError("Missing loop end")
    return info


def structured(blocks, ends, jumps):
    """Forward branches skip blocks until their target. Keep the predicate at the branch."""
    def emit(*lines):
        return {"kind": "exec", "stmts": list(lines)}

    result = [emit("int resume_cf = 0;")] if jumps else []
    indices = {b["index"] for b in blocks}
    # A jump into a loop would bypass its initialization. Only allow jumps
    # that land outside loops or at a top-level loop's starting instruction.
    inside = set()
    nesting = 0
    for block in blocks:
        if nesting:
            inside.add(block["index"])
        nesting += (block["kind"] == "loop") - (block["kind"] == "endloop")
    limit = -1
    depth = 0
    for block in blocks:
        i, kind = block["index"], block["kind"]
        if kind == "loop":
            n = block["loop"]
            # Save the outer address register. A skipped loop takes zero iterations.
            count = "int(lc & 255u)"
            if i < limit:
                count = f"resume_cf <= {i} ? {count} : 0"
            result.append(emit(f"{{ uint lc = loops[{n//4}][{n%4}]; int saved = aL;",
                               f"int lcount = {count};",
                               "int lstep = int(lc << 8) >> 24;",
                               "aL = int((lc >> 8) & 255u);",
                               "for (int li = 0; li < lcount; ++li) {"))
            depth += 1
        elif kind == "endloop":
            pred = ends[i]
            result.append(emit("aL += lstep;", *([f"if ({pred}) break;"] if pred else []),
                               "}", "aL = saved;", "}"))
            depth -= 1
        elif kind in ("exec", "jmp"):
            guard = i < limit
            if guard:
                result.append(emit(f"if (resume_cf <= {i}) {{"))
            if kind == "jmp":
                target = block["target"]
                if depth or target <= i or target not in indices or target in inside:
                    raise ValueError("Expected a forward jump outside a loop")
                limit = max(limit, target)
                block = dict(block, kind="exec", stmts=[f"resume_cf = {target};"])
            result.append(block)
            if guard:
                result.append(emit("}"))
    return result


def translate_dump(tr, path):
    text = path.read_text(encoding="utf-8")
    # The upstream parser expects "exec bN" and "exec !bN".
    text = re.sub(r"^(/\*\s*\d+\.\d+\s*\*/[ \t]*)cexec(e?)(?=[ \t]+!?b\d+\b)",
                  r"\1exec\2", text, flags=re.MULTILINE)
    # Route the SDK's derivative instruction through the fetch parser so the
    # upstream register tracking and predication also apply to the result.
    text = re.sub(r"\bgetGradients\b", "tfetchGradients", text)
    ends = loop_info(text)

    class EffectTranslator(tr.Translator):
        def emit_fetch_texture(self, op, rest):
            if op != "tfetchGradients":
                return super().emit_fetch_texture(op, rest)
            match = re.fullmatch(r"([^,]+),\s*([^,]+),\s*tf\d+", rest)
            if not match or self.stage != "frag":
                raise ValueError("Unsupported derivative fetch")
            coord = self.parse_source(match[2], 2)
            dst, mask = self.parse_result(match[1])
            temp = f"grad{self.tmp_counter()}"
            # Xenos GetTextureGradients returns dx.x, dy.x, dx.y, dy.y.
            self.body.append(f"vec4 {temp} = vec4(dFdx({coord}), dFdy({coord})).xzwy;")
            self.body.extend(self.write_masked(dst, mask, temp, False))

        def generate(self, blocks):
            if not (self.has_loop or self.has_jump):
                return super().generate(blocks)
            jumps = self.has_jump
            self.has_jump = False
            source, meta = super().generate(structured(blocks, ends, jumps))
            meta["has_jump"] = jumps
            return source, meta

    name = path.name.replace(".ucode.", ".")
    return EffectTranslator(text, path.suffix[1:], name).translate()
