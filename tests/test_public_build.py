"""Source-only safety and reproducibility checks. No game data or SDK required."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "tools")]
import build
import check_public
import movie_simd
import mixer_locals
import leaf_locals
import block_locals
import gameplay_cpu
import code_layout
import scene_perf
import renderer_coverage
from shader import schnell, world_effects


class PublicBuildTests(unittest.TestCase):
    def test_shader_change_after_swap(self):
        def report(n):
            return [f"[RA3 layers] frames={n} interval_ms=2500",
                    f"[RA3 scene] frames={n} models={n} batches={n} shadow={n}",
                    f"[RA3 perf] lights={n} infantry=0"]
        legacy = report(60) + report(120)
        self.assertNotIn("short_shaders", next(scene_perf.intervals(legacy))[2])
        lines = ["[RA3 options] swaps=0 short_shaders=1", *report(60),
                 "[RA3 options] swaps=120 short_shaders=0", *report(120), *report(180),
                 "[RA3 options] swaps=181 short_shaders=1", *report(240), *report(300),
                 "[RA3 options] swaps=311 short_shaders=0",
                 "[RA3 options] swaps=319 short_shaders=1", *report(360)]
        rows = list(scene_perf.intervals(lines))
        self.assertEqual([d["short_shaders"] for _, _, d in rows], [1, 0, "mixed", 1, "mixed"])
        self.assertEqual(sum(ms for _, ms, _ in rows), 12500)

    def test_short_shader_keeps_scaling_and_material_discard(self):
        start = ("void main() {\n  vec4 x = texfix(texture(s, uv), tex_scale[0].x);\n"
                 "  if (x.w == 0.0) discard;\n")
        test = ("  // Alpha test (RB_COLORCONTROL)\n  if (alpha.x > 0.5) {\n"
                "    bool pass = x.w > alpha.z;\n    if (!pass) discard;\n  }\n")
        end = "  out_color = x;\n}\n"
        self.assertEqual(schnell.convert(start + test + end), start + end)
        with self.assertRaises(SystemExit):
            schnell.convert(start + test.replace("0.5", "0.25") + end)

    def test_resource_samples(self):
        missing = ["[RA3 gpu] swaps=60 samples=0 sum_permille=0 peak_permille=0 active=0",
                   "[RA3 gpu] swaps=120 samples=2 sum_permille=2001 peak_permille=1001",
                   "[RA3 memory] swaps=240 heap_kib=90 arena_kib="]
        self.assertEqual(scene_perf.resources(missing), ["GPU load unavailable"])
        rows = missing + ["[RA3 gpu] swaps=180 samples=1 sum_permille=0 peak_permille=0 active=1",
                          "[RA3 gpu] swaps=240 samples=3 sum_permille=2000 peak_permille=930 active=1",
                          "[RA3 memory] swaps=240 heap_kib=4096 arena_kib=5120 limit_kib=8192 "
                          "graphics_kib=3072 texture_kib=1024"]
        self.assertEqual(scene_perf.resources(rows), [
            "GPU load mean 50.0%, peak 93.0% (4 samples)",
            "Renderer blocks peak 3.0 MiB, active texture blocks peak 1.0 MiB",
            "Heap used peak 4.0 MiB", "Estimated unused heap minimum 4.0 MiB"])

    def test_forward_only_adjacent_stack_transfers(self):
        for width in ("32", "64"):
            src = "temp.u" + width
            addr = "local_r1.u32 + -64"
            write = f"\tREX_STORE_U{width}({addr}, {src});\n"
            read = f"\tctx.r10.u64 = REX_LOAD_U{width}({addr});"
            pair = write + "\t// stack transfer\n" + read
            result = gameplay_cpu.forward_stack(pair)
            self.assertTrue(result.startswith(write))
            self.assertTrue(result.endswith(f"ctx.r10.u64 = {src};"))
            for keep in (pair.replace("r1.", "r11."), pair.replace("LOAD_U", "MM_LOAD_U"),
                         write + read.replace("-64", "-60"), write + read.replace(width+"(", "8("),
                         write + "loc_00112233:\n" + read, write + "\tcall();\n" + read,
                         write + "\ttemp.u64 = 0;\n" + read):
                self.assertEqual(gameplay_cpu.forward_stack(keep), keep)

    def test_gameplay_cpu_requires_matching_translation(self):
        for name in gameplay_cpu.WORKERS:
            with self.assertRaisesRegex(ValueError, "Unexpected gameplay worker"):
                gameplay_cpu.lower(name, " {\n\treturn;")
        with TemporaryDirectory() as tmp, self.assertRaisesRegex(ValueError, "Missing or duplicate"):
            gameplay_cpu.prepare(Path(tmp), [], Path(tmp), {})

    def test_gameplay_inline_is_scoped_and_requires_unique_direct_calls(self):
        calls = {"A": ("B",), "B": ("C",)}
        direct = "__imp__sub_B(ctx, base);"
        bodies = {"A": " {\n\t" + direct + "\n\treturn;",
                  "B": " {\n\t__imp__sub_C(ctx, base);\n\treturn;",
                  "C": " {\n\tsub_B(ctx, base);\n\tREX_CALL_INDIRECT_FUNC(target);\n\treturn;"}
        with patch.dict(gameplay_cpu.INLINE, calls, clear=True):
            result = gameplay_cpu.inline_calls("A", bodies)
            self.assertEqual(result.count("always_inline"), 2)
            self.assertEqual(result.count("return;"), 3)
            self.assertIn("sub_B(ctx, base);", result)
            self.assertIn("REX_CALL_INDIRECT_FUNC(target);", result)
            self.assertNotIn("__imp__", result)
            for bad in ("", direct + direct):
                with self.assertRaisesRegex(ValueError, "Unexpected direct call"):
                    gameplay_cpu.inline_calls("A", {**bodies, "A": bad})

    def test_gameplay_inline_across_shards_preserves_standalone_entry(self):
        from hashlib import sha256
        caller, callee = "AAAAAAAA", "BBBBBBBB"
        bodies = {caller: " {\n\t__imp__sub_BBBBBBBB(ctx, base);\n\treturn;",
                  callee: " {\n\t__imp__sub_CCCCCCCC(ctx, base);\n\treturn;"}
        digests = {k: sha256(v.encode()).hexdigest() for k, v in bodies.items()}
        with TemporaryDirectory() as tmp, patch.dict(gameplay_cpu.WORKERS, digests, clear=True), \
                patch.dict(gameplay_cpu.INLINE, {caller: (callee,)}, clear=True):
            root = Path(tmp)
            files = ["ra3_recomp.1.cpp", "ra3_recomp.2.cpp"]
            for file, addr in zip(files, (caller, callee)):
                (root / file).write_text(f"DEFINE_REX_FUNC(sub_{addr})" + bodies[addr] + "\n}\n")
            for order in (files, files[::-1]):
                tuned = {}
                gameplay_cpu.prepare(root, order, root, tuned)
                result = tuned[files[0]].read_text()
                self.assertIn("REX_EXTERN(__imp__sub_CCCCCCCC);", result)
                self.assertIn("__imp__sub_CCCCCCCC(ctx, base);", result)
                self.assertNotIn("__imp__sub_BBBBBBBB(ctx, base);", result)
                self.assertNotIn(files[1], tuned)
                self.assertIn("DEFINE_REX_FUNC(sub_BBBBBBBB)", (root / files[1]).read_text())

    def test_gameplay_prefetch_uses_next_node_without_a_load(self):
        from hashlib import sha256
        body = " {\n\t// dcbt r11,r30\n\treturn;"
        with patch.dict(gameplay_cpu.WORKERS, {"822551F8": sha256(body.encode()).hexdigest()}):
            changed = gameplay_cpu.lower("822551F8", body)
        self.assertIn("__builtin_prefetch(base + uint32_t(r30.u32 + 1137u), 0, 3)", changed)
        self.assertNotIn("REX_LOAD", changed)

    def test_scalar_pair_writes_back_only_at_outer_exit(self):
        mode = gameplay_cpu.SCALAR_MODE
        call = "__imp__sub_827DEF40(ctx, base);"
        entry = " {\n\tREX_FUNC_PROLOGUE();\n"
        body = entry + "\t" + call + "\n" + mode + "\tctx.f0.f64 = ctx.f1.f64;\n\treturn;"
        worker = (entry + "\tif (ctx.r4.s32 < 0) {\n" + mode + "\t\treturn;\n\t}\n" +
                  mode + "\tctx.f1.f64 = 1.0;\n\treturn;")
        result = gameplay_cpu.scalar_pair("827DFBA0", body, call, worker)
        self.assertEqual(result.count(mode), 2)
        self.assertNotIn(call, result)
        self.assertIn("pair_f0.f64 = pair_f1.f64;", result)
        self.assertIn("if (pair_r4.s32 < 0)", result)
        self.assertGreater(result.index("ctx.f1 = pair_f1;"), result.index("}();"))
        for unsafe in ("REX_CALL_INDIRECT_FUNC(target);", "ppc_trap(ctx, base, 0);",
                       "ctx.fpscr.enableFlushMode();", call):
            with self.assertRaisesRegex(ValueError, "Unexpected call or mode"):
                gameplay_cpu.scalar_pair("827DFBA0", body, call, worker + unsafe)
        with self.assertRaisesRegex(ValueError, "one final scalar return"):
            gameplay_cpu.scalar_pair("827DFBA0", body + "\n\treturn;", call, worker)
        with self.assertRaisesRegex(ValueError, "both height paths"):
            gameplay_cpu.scalar_pair("827DFBA0", body, call, worker.replace(mode, "", 1))

    def test_active_bits_keeps_per_dispatch_load_and_zero_guard(self):
        call = ("\tctx.r5.u64 = r28.u64;\n\tctx.r4.u64 = REX_LOAD_U32(r31.u32 + 4);\n"
                "\t__imp__sub_AAAAAAAA(ctx, base);\n")
        body = "loc_A:\n\told_test();\n" + call + "loc_B:\n\told_shift();\nloc_C:\n\treturn;"
        result = gameplay_cpu.active_bits(body, "A", "B", "C")
        self.assertNotIn("old_", result)
        self.assertLess(result.index("while (r30.u32)"), result.index("__builtin_ctz"))
        self.assertLess(result.index("__builtin_ctz"), result.index(call))
        self.assertLess(result.index(call), result.index("r30.u32 - 1u"))
        self.assertTrue(result.endswith("loc_C:\n\treturn;"))

    def test_block_locals_synchronize_before_every_boundary(self):
        entry = " {\n\tREX_FUNC_PROLOGUE();\n"
        call = "\t__imp__sub_12345678(ctx, base);\n"
        run = ("\tctx.r10.u64 = REX_LOAD_U32(ctx.r3.u32 + 4);\n"
               "\t// use the address for a second load\n"
               "\tctx.r10.u64 = REX_LOAD_U8(ctx.r10.u32 + ctx.r1.u32);\n"
               "\tctx.r10.s64 = ctx.r10.s64 + ctx.r3.s64;\n"
               "\tREX_STORE_U32(ctx.r4.u32, ctx.r10.u32);\n")
        for boundary in (call, "\tREX_CALL_INDIRECT_FUNC(ctr.u32);\n", "loc_12345678:\n",
                         "\tif (cr6.eq) return;\n", "\tif (!cr0.eq) goto loc_12345678;\n",
                         "\tctx.fpscr.disableFlushMode();\n", "\tctx.f1.f64 = double(temp.f32);\n",
                         "\tctx.r10.u64 = unknown(ctx.r10.u32);\n", "\tctx.r4.u64 = REX_QUERY_TIMEBASE();\n",
                         "\tREX_MM_STORE_U32(ctx.r4.u32, ctx.r10.u32);\n"):
            body = entry + run + boundary + run + call + "\treturn;"
            result = block_locals.lower(body)
            self.assertEqual(result.count("auto block_r10 = ctx.r10;"), 2)
            self.assertEqual(result.count("ctx.r10 = block_r10;"), 2)
            self.assertIn("ctx.r10 = block_r10;\n\t}\n" + boundary + "\t{\n\t\tauto block_r10", result)
            self.assertIn("REX_STORE_U32(ctx.r4.u32, block_r10.u32);", result)
            self.assertNotIn("block_r1.", result)
            self.assertEqual(block_locals.lower(result), result)

    def test_block_locals_reject_unsafe_or_incomplete_input(self):
        call = "\tREX_CALL_INDIRECT_FUNC(ctr.u32);\n"
        loop = "\tctx.r3.u64 = ctx.r3.u64 + 4;\n" * 7
        body = " {\n\tREX_FUNC_PROLOGUE();\n" + call + loop + "\treturn;"
        self.assertNotEqual(block_locals.lower(body), body)
        for bad in ("if (cr6.eq)", "ppc_trap(ctx, base, 0);", "std::atomic_thread_fence(order);",
                    "asm volatile(\"\");", "#if FLAG", "local_r3 = ctx.r3;"):
            broken = body.replace(call, call + "\t" + bad + "\n")
            self.assertEqual(block_locals.lower(broken), broken)
        for untouched in (body.replace(call, ""), body.replace(".u64", ".u32"), body[:-8]):
            self.assertEqual(block_locals.lower(untouched), untouched)

    def test_game_section_order(self):
        layout = code_layout.section_order().splitlines()
        self.assertEqual(layout[1].strip(), "KEEP(*(.crt0))")
        names = code_layout.MAIN + code_layout.RENDER + code_layout.AUDIO
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names):
            self.assertRegex(name, r"^[A-F0-9]{8}$")
            self.assertEqual(layout[3+i].strip(), f"*(.text.__imp__sub_{name})")
        self.assertEqual(layout[-2].strip(), "*(SORT_BY_NAME(.text.__imp__sub_*))")

    def test_guarded_lookup_only_caches_after_check(self):
        guard = "\tif (ctx.r7.s32 == 0 || ctx.r7.u32 < 0u) ppc_trap(ctx, base, 0);"
        entry = " {\n\tREX_FUNC_PROLOGUE();\n\tctx.r7.u64 = REX_LOAD_U32(ctx.r4.u32);\n"
        walk = "\nloc_12345678:\n" + "\tctx.r3.u64 += ctx.r7.u64;\n"*12 + "\treturn;"
        body = entry + guard + walk
        code = leaf_locals.lower(body)
        self.assertTrue(code.startswith(entry + guard + "\n\tauto local_"))
        self.assertIn("local_r3.u64 += local_r7.u64;", code)
        self.assertIn("ctx.r3 = local_r3;", code)
        for extra in ("\tgoto loc_12345678;\n", "\treturn;\n", "loc_ABCDEFAB:\n",
                      guard + "\n", "\tif (cr6.lt) {\n", "\tcall(ctx);\n"):
            changed = entry + extra + guard + walk
            self.assertEqual(leaf_locals.lower(changed), changed)
        for other in (guard.replace("base, 0", "base, 1"), guard.replace("r7.u32", "r6.u32"),
                      guard + "\n\tREX_CALL_INDIRECT_FUNC(ctr.u32);", guard + "\n\tcall(ctx);"):
            changed = entry + other + walk
            self.assertEqual(leaf_locals.lower(changed), changed)

    def test_leaf_registers_and_early_exits(self):
        body = " {\n\tREX_FUNC_PROLOGUE();\n" + (
            "\tctx.r3.u64 = REX_LOAD_U32(ctx.r4.u32);\n"
            "\tctx.r5.u64 = ctx.r3.u64;\n"
            "\tctx.v1 = ctx.v0;\n" * 4
        ) + "\tif (cr6.eq) return;\n\tctx.r4.u32 += 4;\n\treturn;"
        code = leaf_locals.lower(body)
        self.assertIn("local_r3.u64 = REX_LOAD_U32(local_r4.u32);", code)
        first, last, _ = code.split("return;")
        self.assertIn("if (cr6.eq) {", first)
        for reg in ("r3", "r4", "v1", "r5"):
            self.assertIn(f"auto local_{reg} = ctx.{reg};", first)
            self.assertIn(f"ctx.{reg} = local_{reg};", first.split("if (cr6.eq) {")[1])
            self.assertIn(f"ctx.{reg} = local_{reg};", last)
        for line in ("__imp__sub_12345678(ctx, base);", "sub_12345678(ctx, base);",
                     "REX_CALL_INDIRECT_FUNC(ctr.u32);", "REX_MM_STORE_U32(0, 0);",
                     "REX_QUERY_TIMEBASE();", "REX_OTHER();", "call(&ctx);",
                     "ctx.fpscr.disableFlushMode();", "ctx.f0.u64 = ctx.r5.u64;",
                     "ctx.v1.f32[0] = 0;", "__builtin_trap();",
                     "if (flag) return;", "std::atomic_thread_fence(order);"):
            changed = body.replace("ctx.v1 = ctx.v0;", line, 1)
            self.assertEqual(leaf_locals.lower(changed), changed)
        self.assertEqual(leaf_locals.lower(body[:-7]), body[:-7])

    def test_leaf_pass_keeps_movie_mixer_and_dispatch(self):
        body = " {\n\tREX_FUNC_PROLOGUE();\n" + "\tctx.r3.u64 += ctx.r4.u64;\n"*12 + "\treturn;\n}\n"
        special = [next(iter(jobs.WORKERS)) for jobs in (movie_simd, mixer_locals)]
        source = "".join("DEFINE_REX_FUNC(sub_" + addr + ")" + body for addr in special)
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            name = "ra3_recomp.1.cpp"
            original = folder / name
            original.write_text("original")
            tuned = {name: folder / "mixer.cpp"}
            prepared = source + "DEFINE_REX_FUNC(sub_12345678)" + body
            tuned[name].write_text(prepared, newline="\r\n")
            self.assertEqual(leaf_locals.prepare(folder, [name, "ra3_register.cpp"], folder, tuned), 1)
            self.assertTrue(tuned[name].read_text().startswith(source))
            self.assertEqual(tuned[name].read_text().count("auto local_r3"), 1)
            self.assertEqual(original.read_text(), "original")
            self.assertEqual((folder / "mixer.cpp").read_text(), prepared)

    def test_constant_pages(self):
        head = "#version 460\nlayout(std140, binding = 0) uniform Consts { vec4 c[256]; };\n"
        pages = world_effects.constant_pages
        helpers = ("vec4 xmad(vec4 a, vec4 b, vec4 c) { return a * b + c; }\n"
                   "float xmads(float a, float b, float c) { return a * b + c; }\n")
        self.assertEqual(pages(head + helpers + "vec4 v = c[31];"), 2)
        self.assertEqual(pages(head + helpers + "vec4 v = c[i];"), 0xffff)
        self.assertEqual(pages(head + "vec4 a=c[0]+c[15]+c[16]+c[119]+c[255];"), 0x8083)
        for expr in ("c[clamp(128 + a0, 0, 255)]", "c[4+i]", "c[256]", "c[010]", "f(c)"):
            self.assertEqual(pages(head + "vec4 a=c[1]+" + expr + ";"), 0xffff)
        self.assertEqual(pages(head + "#define BANK c\n"), 0xffff)
        self.assertEqual(pages("vec4 a=c[2];"), 0xffff)

    def test_world_fragment_bindings(self):
        with TemporaryDirectory() as tmp:
            for name, path in world_effects.generate(Path(tmp)).items():
                if name != "beam":
                    self.assertNotRegex(path.read_text(), r"binding\s*=\s*0\s*\)\s*uniform\s+\w+\s*\{", name)

    def test_batch_counters(self):
        def sample(n):
            return [f"[RA3 layers] frames={n} interval_ms=2000",
                    f"[RA3 scene] frames={n} models={n} batches={n} shadow={n}",
                    f"[RA3 perf] lights={n} infantry=0 " + " ".join(
                        f"{k}={n*i}" for i,k in enumerate(scene_perf.SUBMISSION,1))]
        _, _, row = next(scene_perf.intervals(sample(60)+sample(120)))
        self.assertEqual([row[k] for k in scene_perf.SUBMISSION], [60,120,180,240,300,360])

    def test_skipped_pairs(self):
        catalog={"ABC":{"second","first"}}
        lines=["[RA3 skip] ps=abc vs=def result=pair primitive=4 window=1280x720 mask=f",
               "[RA3 skip] ps=ddd vs=def result=aux-texture primitive=4 window=512x512 mask=0",
               "[RA3 skip] ps=abc vs=def", "[RA3 perf] bolts=5"]
        report=list(renderer_coverage.skipped(lines,catalog))
        self.assertEqual(len(report),2)
        self.assertIn("first, second  ABC  pair",report[0])
        self.assertIn("unknown  DDD  aux-texture",report[1])

    def test_session_report_counts(self):
        def report(n):
            return [f"[RA3 layers] frames={n} interval_ms=2000 grid_hits={n*8} insets={n} inset_miss=2 gamma={n*2}",
                    f"[RA3 scene] frames={n} models={n} batches={n} shadow={n}",
                    f"[RA3 perf] lights={n} infantry=0"]
        rows=list(scene_perf.intervals(report(60)+report(120)+report(180)[:2]))
        self.assertEqual(len(rows),1)
        mode,ms,sample=rows[0]
        self.assertEqual((mode,ms),(0,2000))
        self.assertEqual([sample[k] for k in ("grid_hits","insets","inset_miss","gamma")],[480,60,0,120])
        self.assertNotIn("bolts",sample)
        def effects(n):
            rows=report(n)
            rows[-1]+="".join(f" {k}={n*i}" for i,k in enumerate(scene_perf.EFFECTS,1))
            return rows
        rows=list(scene_perf.intervals(effects(60)+effects(120)+report(180)))
        self.assertEqual([rows[0][2][k] for k in scene_perf.EFFECTS],list(range(60,481,60)))
        self.assertNotIn("bolts",rows[1][2])
        def meshes(n):
            rows=report(n)
            rows[-1]+=f" large_hits={2*n} mesh_misses={n*3}"
            return rows
        rows=list(scene_perf.intervals(report(60)+meshes(120)+meshes(180)))
        self.assertNotIn("large_hits",rows[0][2])
        self.assertEqual([rows[1][2][k] for k in scene_perf.MESH],[120,180])
        def maps(n):
            rows=report(n)
            rows[-1]+="".join(f" {k}={i*n}" for i,k in enumerate(scene_perf.MAPS,1))
            return rows
        rows=list(scene_perf.intervals(maps(60)+maps(120)+report(180)))
        self.assertEqual([rows[0][2][k] for k in scene_perf.MAPS],[60,120,180,240,300,360])
        self.assertNotIn("fog",rows[1][2])
        def terrain(n, total):
            rows=report(n)
            rows[-1]+=f" grid_reuses={n*3} grid_uploads={n} grid_bypasses=0 grid_kib={total}"
            return rows
        rows=list(scene_perf.intervals(report(60)+terrain(120,2000)+terrain(180,2512)+terrain(240,100)))
        self.assertNotIn("grid_reuses",rows[0][2])
        self.assertEqual([rows[1][2][k] for k in scene_perf.GRID],[180,60,0,512])
        self.assertNotIn("grid_kib",rows[2][2])

    def test_movie_windows(self):
        def row(n,changes):
            return ["[RA3 layers] frames=45 interval_ms=1200",
                    "[RA3 scene] frames=15",
                    f"[RA3 perf] video={n} changes={changes} held_copies_saved={n-changes}"]
        lines=row(4,2)+row(64,30)+row(124,59)+row(125,59)+row(185,59)+row(245,121)
        self.assertEqual(list(scene_perf.movies(lines)), [(2400,120,57,63),(1200,60,0,60)])
        self.assertEqual(list(scene_perf.movies(row(5,3)+row(65,31)[:2])), [])

    def test_ui_windows(self):
        def row(n,world=0,video=0):
            return [f"[RA3 layers] frames={n} draws={n*90} interval_ms=2700",
                    f"[RA3 scene] frames={world}", f"[RA3 perf] video={video}"]
        lines=row(0)+row(60)+row(120,5)+row(180,5,1)+row(185,5,1)+row(245,5,1)
        self.assertEqual(list(scene_perf.ui_windows(lines)),[(60,2700,5400),(245,2700,5400)])
        self.assertEqual(list(scene_perf.ui_windows(row(0)+row(10)[:1]+row(60))),[])
        self.assertEqual(list(scene_perf.ui_windows(row(0)+["[RA3 view] scene=1"]+row(60))),[])

    def test_shuffled_units(self):
        with TemporaryDirectory() as temp:
            folder = Path(temp)
            files = ["unit37.cpp", "unit2.cpp", "no-workers.cpp"]
            jobs = list(reversed(movie_simd.WORKERS))
            for name, addresses in zip(files, [jobs[:3], jobs[3:], []]):
                (folder / name).write_text("".join(f"DEFINE_REX_FUNC(sub_{k}) {{}}\n" for k in addresses))
            seen = []
            def record(key, text):
                seen.append(key)
                return text
            with patch.object(movie_simd, "lower", record):
                self.assertEqual(set(movie_simd.prepare(folder, files, folder)), set(files[:2]))
                self.assertEqual(seen, jobs)
                for bad in [files[:1], files + files[:1]]:
                    with self.assertRaises(ValueError):
                        movie_simd.prepare(folder, bad, folder)

    def test_reconstruction_jobs_and_stores(self):
        for job in ("829865C8", "82986820", "829869E8"):
            self.assertIn(job, movie_simd.WORKERS)
            with self.assertRaisesRegex(ValueError, "store layout"):
                movie_simd.reconstruct("{ // mflr r12\nreturn; }", job)

    def test_movie_scalar_call_boundaries(self):
        body = """{
    REX_FUNC_PROLOGUE();
    ctx.r3.u32 = ctx.r1.u32 + ctx.r12.u32;
    __imp__sub_12345678(ctx, base);
    ctx.r3.u64 += ctx.r12.u64;
    return;
loc_other:
    return;
}"""
        code = movie_simd.scalar_locals(body)
        before, after = code.split("__imp__sub_12345678(ctx, base);")
        self.assertIn("local_r3.u32 = ctx.r1.u32 + local_r12.u32;", before)
        for r in ("r3", "r12"):
            self.assertIn(f"ctx.{r} = local_{r};", before)
            self.assertLess(after.index(f"local_{r} = ctx.{r};"), after.index("local_r3.u64 +="))
            self.assertEqual(after.count(f"ctx.{r} = local_{r};"), 2)
        for bad in ("REX_CALL_FUNC(next);", "if (flag) return;", "__imp__next(ctx, base);"):
            with self.assertRaisesRegex(ValueError, "call boundary"):
                movie_simd.scalar_locals(body.replace("return;", bad, 1))

    def test_mixer_registers_and_call_boundaries(self):
        from hashlib import sha256
        body = """ {
    REX_FUNC_PROLOGUE();
    ctx.f1.u64 = ctx.r3.u64;
    ctx.v4 = ctx.v11;
    __imp__sub_12345678(ctx, base);
    ctx.f1.u64 = ctx.lr;
    return;"""
        key = "12345678"
        with patch.dict(mixer_locals.WORKERS, {key: sha256(body.encode()).hexdigest()}, clear=True):
            with self.assertRaisesRegex(ValueError, "translation"):
                mixer_locals.lower(key, body + " ")
            with TemporaryDirectory() as tmp:
                folder = Path(tmp)
                filename = "slot.cpp"
                original = folder / filename
                original.write_text("original\n")
                movie = folder / "movie.cpp"
                movie.write_text("movie\nDEFINE_REX_FUNC(sub_" + key + ")" + body + "\n}\n", newline="\r\n")
                tuned = {filename: movie}
                mixer_locals.prepare(folder, [filename], folder, tuned)
                code = tuned[filename].read_text()
                self.assertTrue(code.startswith("movie\n"))
                self.assertEqual(original.read_text(), "original\n")
                self.assertIn("local_f1.u64 = ctx.lr;", code)
                before, after = code.split("__imp__sub_12345678(ctx, base);")
                for r in ("r3", "f1", "v4", "v11"):
                    self.assertIn(f"ctx.{r} = local_{r};", before)
                    self.assertIn(f"local_{r} = ctx.{r};", after)
                    self.assertIn(f"ctx.{r} = local_{r};", after)
                with self.assertRaisesRegex(ValueError, "one definition"):
                    mixer_locals.prepare(folder, [], folder, {})

    def test_changed_worker_fails_before_rewriting(self):
        for address in movie_simd.WORKERS:
            with self.assertRaisesRegex(ValueError, "Unexpected movie translation"):
                movie_simd.lower(address, f"DEFINE_REX_FUNC(sub_{address}) {{}}")

    def test_incomplete_inventory(self):
        with self.assertRaisesRegex(ValueError, "complete"):
            build.inventory({})
        with TemporaryDirectory() as temp:
            folder = Path(temp)
            startup = folder / "startup"
            with self.assertRaisesRegex(ValueError, "original files"):
                build.extracted(folder, startup)
            self.assertFalse(startup.exists())

    def test_private_files_are_rejected(self):
        for name in ("out/report.txt", "game/config.json", "ra3/generated/a.cpp",
                     "ra3_recomp.12.cpp", "shader_1234567812345678.glsl", "test.nro",
                     "default.xex", "disc.iso", "cover.jpg", "clip.vp6", "lib.a"):
            entry = f"100644 blob deadbeef 10\t{name}\0".encode()
            with self.subTest(name=name), patch.object(check_public, "git", return_value=entry):
                with self.assertRaises(ValueError):
                    check_public.inspect("fake", {})


if __name__ == "__main__":
    unittest.main()
