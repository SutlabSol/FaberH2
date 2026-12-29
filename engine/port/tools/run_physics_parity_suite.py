#!/usr/bin/env python3
"""Automated FaberH2 Real-Map Physics Parity & Anomaly Gauntlet.

Runs:
  1. faberh2_tests.exe (including ok68 Havok 2.x parity & stress scorecard)
  2. engine/port/tests/test_compare_traces.py
  3. Headless real-map runs with --physics-trace across coagulation, lockout,
     colossus, and 01b_spacestation (vehicles, slopes, stairs, conveyors, ragdolls)
  4. Tick-for-tick determinism check (lockout run 1 vs run 2 via compare_traces.py)
  5. 30 Hz vs 60 Hz (--fps 60 --interp) physics stability comparison
  6. Optional --compare-reference <havok_ref.json> against a user-captured retail
     Halo 2 Havok 2.x trace.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

PORT_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = PORT_DIR.parent.parent
SUITE_ROOT = REPO_ROOT.parent.parent
ENGINE_EXE = PORT_DIR / "build" / "win32-release" / "faberh2_engine.exe"
TESTS_EXE = PORT_DIR / "build" / "win32-release" / "faberh2_tests.exe"
COMPARE_PY = PORT_DIR / "tools" / "compare_traces.py"
DEFAULT_GAME_DIR = SUITE_ROOT / "FaberOnline" / "FaberOnline - Testing" / "build" / "windows" / "Suite" / "FaberH2" / "game_data"

MAP_SCENARIOS = [
    ("coagulation", "mp", 300, ["--test-walk", "--test-grenade"]),
    ("lockout", "mp", 300, ["--seed", "1337", "--test-walk", "--test-fire", "--test-grenade"]),
    ("colossus", "mp", 300, ["--test-walk", "--test-grenade"]),
    ("01b_spacestation", "campaign", 360, ["--test-walk", "--test-fire", "--test-grenade"]),
]


def run_engine_trace(
    game_dir: Path,
    user_dir: Path,
    map_name: str,
    mode: str,
    max_frames: int,
    extra_args: list[str],
    trace_path: Path,
    timeout_s: int = 90,
) -> tuple[int, dict | None]:
    if user_dir.exists():
        shutil.rmtree(user_dir, ignore_errors=True)
    user_dir.mkdir(parents=True, exist_ok=True)
    if trace_path.exists():
        trace_path.unlink()
    sum_path = Path(str(trace_path) + ".summary.json")
    if sum_path.exists():
        sum_path.unlink()

    cmd = [
        str(ENGINE_EXE),
        "--headless",
        "--game-dir", str(game_dir),
        "--user-dir", str(user_dir),
        "--map", map_name,
        "--mode", mode,
        "--max-frames", str(max_frames),
        "--physics-trace", str(trace_path),
        *extra_args,
    ]
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        rc = res.returncode
    except subprocess.TimeoutExpired:
        print(f"  [TIMEOUT] {map_name} exceeded {timeout_s}s")
        return -1, None

    summary = None
    if sum_path.is_file():
        try:
            summary = json.loads(sum_path.read_text(encoding="utf-8"))
        except Exception as exc:
            print(f"  [WARN] bad summary json for {map_name}: {exc}")
    return rc, summary


def main() -> int:
    ap = argparse.ArgumentParser(description="Run FaberH2 Physics Parity & Stress Suite.")
    ap.add_argument("--game-dir", type=Path, default=DEFAULT_GAME_DIR)
    ap.add_argument("--out-dir", type=Path, default=None)
    ap.add_argument("--keep-traces", action="store_true")
    ap.add_argument("--compare-reference", type=Path, default=None)
    ap.add_argument("--ref-map", default="lockout")
    args = ap.parse_args()

    print("=== 1. Unit & Synthetic Havok Parity Scorecard (faberh2_tests.exe) ===")
    if not TESTS_EXE.is_file():
        print(f"[FAIL] Missing {TESTS_EXE}")
        return 1
    ut = subprocess.run([str(TESTS_EXE)], capture_output=True, text=True, timeout=60, cwd=str(REPO_ROOT))
    for line in ut.stdout.splitlines():
        if any(k in line for k in ("[SCORECARD]", "1. ", "2. ", "3. ", "4. ", "5. ", "6. ", "v0500_", "v0510_", "v0540_", "v0560_", "v0561_", "v0570_", "v0571_", "v0572_", "v0370_", "v0340_", "Result:")):
            print(" ", line)
    if ut.returncode != 0:
        print(f"[FAIL] faberh2_tests.exe exited {ut.returncode}")
        return ut.returncode

    print("\n=== 2. Differential Trace Comparator Self-Test ===")
    ct = subprocess.run([sys.executable, "-m", "unittest", str(PORT_DIR / "tests" / "test_compare_traces.py")], capture_output=True, text=True)
    print(f"  rc={ct.returncode} ({'PASS' if ct.returncode == 0 else 'FAIL'})")
    if ct.returncode != 0:
        print(ct.stderr)
        return ct.returncode

    if not args.game_dir.is_dir() or not ENGINE_EXE.is_file():
        print(f"\n[SKIP] Real-map gauntlet skipped (game_dir={args.game_dir.is_dir()}, engine={ENGINE_EXE.is_file()})")
        return 0

    cleanup_tmp = args.out_dir is None and not args.keep_traces
    work = args.out_dir if args.out_dir else Path(tempfile.mkdtemp(prefix="faberh2_phys_"))
    work.mkdir(parents=True, exist_ok=True)
    rows: list[tuple[str, int, dict | None]] = []

    try:
        print(f"\n=== 3. Real Retail Halo 2 Map Gauntlet ({args.game_dir}) ===")
        for map_name, mode, frames, extras in MAP_SCENARIOS:
            mfile = args.game_dir / "maps" / f"{map_name}.map"
            if not mfile.is_file():
                print(f"  [SKIP] {map_name}.map not found in game-dir")
                continue
            trace_p = work / f"{map_name}_run1.json"
            print(f"  Running {map_name} ({mode}, {frames} frames)...", flush=True)
            rc, summ = run_engine_trace(args.game_dir, work / f"u_{map_name}", map_name, mode, frames, extras, trace_p)
            rows.append((map_name, rc, summ))

        print("\n=== 4. Tick-for-Tick Determinism Check (lockout run1 vs run2) ===")
        l1 = work / "lockout_run1.json"
        l2 = work / "lockout_run2.json"
        if l1.is_file():
            rc2, _ = run_engine_trace(args.game_dir, work / "u_lockout2", "lockout", "mp", 300, ["--seed", "1337", "--test-walk", "--test-fire", "--test-grenade"], l2)
            det_out = work / "det_diff"
            if det_out.exists():
                shutil.rmtree(det_out, ignore_errors=True)
            cmp = subprocess.run([sys.executable, str(COMPARE_PY), str(l1), str(l2), "--out", str(det_out)], capture_output=True, text=True)
            if cmp.returncode == 0:
                print("  [PASS] Determinism: EXACT BIT-FOR-BIT MATCH across identical lockout runs")
            elif cmp.returncode == 1 and (det_out / "report.json").is_file():
                rep = json.loads((det_out / "report.json").read_text(encoding="utf-8"))
                print(f"  [DIFF] First divergence: {rep.get('difference')}")
            else:
                print(f"  [INFO] Determinism check rc={cmp.returncode} (run2 rc={rc2}) {cmp.stdout.strip()} {cmp.stderr.strip()}")

        print("\n=== 5. 30 Hz vs 60 Hz (--fps 60 --interp) Physics Parity Check ===")
        l60 = work / "lockout_60fps.json"
        if (args.game_dir / "maps" / "lockout.map").is_file():
            rc60, s60 = run_engine_trace(args.game_dir, work / "u_lockout60", "lockout", "mp", 600, ["--seed", "1337", "--fps", "60", "--interp", "--test-walk", "--test-fire", "--test-grenade"], l60)
            rows.append(("lockout@60fps", rc60, s60))

        if args.compare_reference and args.compare_reference.is_file():
            print(f"\n=== 6. External Reference Havok 2.x Diff ({args.compare_reference}) ===")
            cand = work / f"{args.ref_map}_run1.json"
            ref_out = work / "ref_diff"
            if ref_out.exists():
                shutil.rmtree(ref_out, ignore_errors=True)
            cmp = subprocess.run([sys.executable, str(COMPARE_PY), str(args.compare_reference), str(cand), "--out", str(ref_out)], capture_output=True, text=True)
            print(f"  rc={cmp.returncode} {cmp.stdout.strip()}")

        print("\n=== FaberH2 Real-Map Physics Scorecard ===")
        hdr = f"{'Map':<18} {'RC':>3} {'Ticks':>5} {'AvgMS':>7} {'MaxMS':>7} {'Act':>4} {'Veh':>3} {'Prp':>3} {'Rag':>3} {'Hits':>6} {'NaN':>4} {'Tun':>4} {'VCrp':>4} {'BFlk':>4} {'BSlp':>4} {'Ovlp':>4} {'RStr':>4} {'RFz':>4}"
        print(hdr)
        print("-" * len(hdr))
        for name, rc, s in rows:
            if not s:
                print(f"{name:<18} {rc:>3} (no summary)")
                continue
            print(
                f"{name:<18} {rc:>3} {s.get('ticks',0):>5} {s.get('avg_step_ms',0):>7.3f} {s.get('max_step_ms',0):>7.3f} "
                f"{s.get('max_active_bodies',0):>4} {s.get('max_active_vehicles',0):>3} {s.get('max_active_props',0):>3} {s.get('max_active_ragdolls',0):>3} "
                f"{s.get('total_collision_hits',0):>6} {s.get('nan_or_runaway_events',0):>4} {s.get('tunnel_snap_events',0):>4} "
                f"{s.get('parked_veh_creep_events',0):>4} {s.get('biped_ground_flicker_events',0):>4} {s.get('biped_slope_creep_events',0):>4} "
                f"{s.get('prop_overlap_events',0):>4} {s.get('ragdoll_stretch_events',0):>4} {s.get('ragdoll_midair_freeze_events',0):>4}"
            )
    finally:
        if cleanup_tmp:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print(f"\nTraces saved in: {work}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
