import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL_PATH = Path(__file__).resolve().parent.parent / "tools" / "compare_traces.py"


def _write_json(path: Path, obj: dict) -> None:
    path.write_text(json.dumps(obj), encoding="utf-8")


def _base(tool: str, settings: dict, records: list, rev: str = "revA", seed: int = 42) -> dict:
    return {
        "schema": 1,
        "tool": tool,
        "source_revision": rev,
        "configuration": {"platform": "win32-x86"},
        "seed": seed,
        "settings": settings,
        "records": records,
    }


class TestCompareTraces(unittest.TestCase):
    def _run(self, ref: Path, cand: Path, out: Path):
        return subprocess.run(
            [sys.executable, str(TOOL_PATH), str(ref), str(cand), "--out", str(out)],
            capture_output=True,
            text=True,
        )

    def test_rendering_diff_and_mask(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            px_a = "000000ff" * 16
            px_b = bytearray(bytes.fromhex(px_a))
            off = (1 * 4 + 2) * 4
            px_b[off : off + 4] = b"\xff\x00\x00\xff"
            rec_a = [{"tick": 31, "camera": "player_0", "inputs": {"move": 0}, "targets": {"color": {"width": 4, "height": 4, "rgba": px_a}}}]
            rec_b = [{"tick": 31, "camera": "player_0", "inputs": {"move": 0}, "targets": {"color": {"width": 4, "height": 4, "rgba": px_b.hex()}}}]
            ra, rb = d / "r.json", d / "c.json"
            _write_json(ra, _base("rendering", {"format": "rgba8"}, rec_a))
            _write_json(rb, _base("rendering", {"format": "rgba8"}, rec_b, rev="revB"))

            res_same = self._run(ra, ra, d / "out_same")
            self.assertEqual(res_same.returncode, 0)

            out_diff = d / "out_diff"
            res_diff = self._run(ra, rb, out_diff)
            self.assertEqual(res_diff.returncode, 1)
            rep = json.loads((out_diff / "report.json").read_text(encoding="utf-8"))
            self.assertEqual(rep["difference"]["bounds"], [2, 1, 2, 1])
            self.assertEqual(rep["difference"]["changed_pixels"], 1)
            self.assertTrue((out_diff / "difference.png").is_file())

    def test_audio_diff(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            st = {"sample_rate": 44100, "channels": ["L", "R"], "frames": 4}
            sa = [[0, 0], [8000, -4000], [100, 100], [0, 0]]
            sb = [[0, 0], [-4000, 8000], [100, 100], [0, 0]]
            ra, rb = d / "a.json", d / "b.json"
            _write_json(ra, _base("audio", st, [{"tick": 14, "inputs": {"event": "imp"}, "samples": sa}]))
            _write_json(rb, _base("audio", st, [{"tick": 14, "inputs": {"event": "imp"}, "samples": sb}], rev="revB"))
            out = d / "out"
            res = self._run(ra, rb, out)
            self.assertEqual(res.returncode, 1)
            rep = json.loads((out / "report.json").read_text(encoding="utf-8"))
            self.assertEqual(rep["difference"]["channel"], "L")
            self.assertEqual(rep["difference"]["sample_start"], 1)
            self.assertEqual(rep["difference"]["reference_first"], 8000)
            self.assertEqual(rep["difference"]["candidate_first"], -4000)

    def test_physics_matchmaking_simulation_and_blocked(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            # Physics
            pa, pb = d / "pa.json", d / "pb.json"
            _write_json(pa, _base("physics", {"step_seconds": 0.0333}, [{"tick": 9, "inputs": {"g": -9.8}, "contacts": {"count": 1}}]))
            _write_json(pb, _base("physics", {"step_seconds": 0.0333}, [{"tick": 9, "inputs": {"g": -9.8}, "contacts": {"count": 0}}]))
            self.assertEqual(self._run(pa, pb, d / "op").returncode, 1)

            # Matchmaking
            ma, mb = d / "ma.json", d / "mb.json"
            _write_json(ma, _base("matchmaking", {"hopper": 1}, [{"tick": 1, "inputs": {"xp": 7750}, "skill_level": 19}]))
            _write_json(mb, _base("matchmaking", {"hopper": 1}, [{"tick": 1, "inputs": {"xp": 7750}, "skill_level": 20}]))
            self.assertEqual(self._run(ma, mb, d / "om").returncode, 1)

            # Simulation pass + diff
            sa, sb = d / "sa.json", d / "sb.json"
            _write_json(sa, _base("simulation", {"hz": 30}, [{"tick": 1, "inputs": {"btn": 0}, "random_seed": 378494188}]))
            _write_json(sb, _base("simulation", {"hz": 30}, [{"tick": 1, "inputs": {"btn": 0}, "random_seed": 2479403867}]))
            self.assertEqual(self._run(sa, sa, d / "os_same").returncode, 0)
            self.assertEqual(self._run(sa, sb, d / "os_diff").returncode, 1)

            # Blocked: missing file, existing output dir, seed mismatch
            self.assertEqual(self._run(d / "missing.json", sa, d / "ob1").returncode, 2)
            self.assertEqual(self._run(sa, sa, d / "os_same").returncode, 2)
            sc = d / "sc.json"
            _write_json(sc, _base("simulation", {"hz": 30}, [{"tick": 1, "inputs": {"btn": 0}, "random_seed": 1}], seed=99))
            self.assertEqual(self._run(sa, sc, d / "ob2").returncode, 2)


if __name__ == "__main__":
    unittest.main()
