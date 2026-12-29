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


class PublicBuildTests(unittest.TestCase):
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
