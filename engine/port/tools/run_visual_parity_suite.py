#!/usr/bin/env python3
"""Automated FaberH2 Visual Parity & Render Telemetry Scorecard.

Runs:
  1. faberh2_tests.exe (cwd=REPO_ROOT) extracting visual-parity, shader,
     lighting, shadow, fog, bloom, alpha-test, refraction, EMBM water, and
     camera interpolation checks.
  2. Headless real-map render telemetry gauntlet across coagulation, lockout,
     colossus, and 01b_spacestation (--max-frames 120), parsing d3d, tri, sky,
     ui_q, txt_q, tex_up stats and scanning logs for Vulkan/shader/pipeline errors.
  3. Optional --capture-frames mode (--screenshot <tmp.bmp> --screenshot-frame 90
     --max-frames 95) computing black-screen %, blown-out white %, mean
     luminance, RGB balance, optional compare_traces.py pixel-diff mask against
     --compare-reference <ref.json>, and immediately deleting all temporary
     captures in a finally block.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import struct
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
DEFAULT_GAME_DIR = (
    SUITE_ROOT
    / "FaberOnline"
    / "FaberOnline - Testing"
    / "build"
    / "windows"
    / "Suite"
    / "FaberH2"
    / "game_data"
)

VISUAL_TEST_KEYS = (
    "v019_cubemap_shadow_decal_packing",
    "v022_visual_parity",
    "v025_emblems_decals_hud_flares",
    "v026_phase4_shaders_lighting_shadows",
    "v027_phase1_xbox_fog_bloom_particles",
    "v0322_multipass_transparent_and_cutscene_revert",
    "v0323_p8_bump_alphatest_parity",
    "v0330_visual_parity_refraction_bloom_weather",
    "v0374_camera_relative_view_proj",
    "embm_water_and_signed_bumps",
    "v0397_camera_pivot_interp",
    "v0470_mcc13_and_interp_upgrades",
    "v0570_xemu_tu15_visual_physics_parity",
    "v0571_xbox_1to1_and_faberh2_split",
    "v0572_xbox_4x3_ui_pillarbox_parity",
    "Result:",
)

MAP_SCENARIOS = [
    ("coagulation", "mp", 120),
    ("lockout", "mp", 120),
    ("colossus", "mp", 120),
    ("01b_spacestation", "campaign", 120),
]

FRAME_RE = re.compile(
    r"frame\s+(?P<frame>\d+)\s+presented\s+\("
    r"map='(?P<map>[^']*)',\s*"
    r"loaded=(?P<loaded>-?\d+),\s*"
    r"pregame=(?P<pregame>-?\d+),\s*"
    r"pending=(?P<pending>-?\d+),\s*"
    r"ui_io=(?P<ui_io>-?\d+),\s*"
    r"ui_dlg=(?P<ui_dlg>-?\d+),\s*"
    r"d3d=(?P<d3d>-?\d+),\s*"
    r"tri=(?P<tri>-?\d+),\s*"
    r"sky=(?P<sky>-?\d+),\s*"
    r"ui_q=(?P<ui_q>-?\d+),\s*"
    r"txt_q=(?P<txt_q>-?\d+),\s*"
    r"tex_up=(?P<tex_up>-?\d+)\)"
)

ERROR_TOKENS = (
    "vk_error",
    "validation error",
    "shader compile failed",
    "device lost",
    "failed to create",
    "pipeline_error",
)


def parse_bmp_stats(bmp_path: Path) -> tuple[dict | None, tuple[int, int, bytes] | None]:
    """Parse an uncompressed 24-bit or 32-bit BMP in pure Python."""
    data = bmp_path.read_bytes()
    if len(data) < 54 or data[0:2] != b"BM":
        return None, None
    pixel_offset = struct.unpack_from("<I", data, 10)[0]
    dib_size = struct.unpack_from("<I", data, 14)[0]
    if dib_size < 40 or len(data) < pixel_offset:
        return None, None
    width = struct.unpack_from("<i", data, 18)[0]
    raw_height = struct.unpack_from("<i", data, 22)[0]
    bpp = struct.unpack_from("<H", data, 28)[0]
    compression = struct.unpack_from("<I", data, 30)[0]
    if width <= 0 or raw_height == 0 or bpp not in (24, 32) or compression not in (0, 3):
        return None, None

    top_down = raw_height < 0
    height = abs(raw_height)
    bytes_per_px = bpp // 8
    stride = ((width * bytes_per_px + 3) // 4) * 4
    if len(data) < pixel_offset + stride * height:
        return None, None

    total_px = width * height
    black_px = 0
    white_px = 0
    sum_r = 0.0
    sum_g = 0.0
    sum_b = 0.0
    sum_luma = 0.0
    rgba_out = bytearray(total_px * 4)

    for y in range(height):
        src_y = y if top_down else (height - 1 - y)
        row_off = pixel_offset + src_y * stride
        dst_off = y * width * 4
        for x in range(width):
            p = row_off + x * bytes_per_px
            b = data[p]
            g = data[p + 1]
            r = data[p + 2]
            a = data[p + 3] if bytes_per_px == 4 else 255
            luma = 0.2126 * r + 0.7152 * g + 0.0722 * b
            sum_r += r
            sum_g += g
            sum_b += b
            sum_luma += luma
            if luma < 4.0:
                black_px += 1
            if luma > 251.0:
                white_px += 1
            o = dst_off + x * 4
            rgba_out[o] = r
            rgba_out[o + 1] = g
            rgba_out[o + 2] = b
            rgba_out[o + 3] = a

    stats = {
        "width": width,
        "height": height,
        "black_pct": (black_px * 100.0) / total_px,
        "white_pct": (white_px * 100.0) / total_px,
        "mean_luma": sum_luma / total_px,
        "mean_r": sum_r / total_px,
        "mean_g": sum_g / total_px,
        "mean_b": sum_b / total_px,
    }
    return stats, (width, height, bytes(rgba_out))


def write_rendering_trace(
    trace_path: Path,
    map_name: str,
    frame_idx: int,
    width: int,
    height: int,
    rgba_bytes: bytes,
) -> None:
    """Emit a compact schema-v1 rendering trace (downsampled up to 128px wide)."""
    step = max(1, (width + 127) // 128)
    tw = (width + step - 1) // step
    th = (height + step - 1) // step
    hex_rows: list[str] = []
    for ty in range(th):
        sy = min(height - 1, ty * step)
        row_parts: list[str] = []
        for tx in range(tw):
            sx = min(width - 1, tx * step)
            off = (sy * width + sx) * 4
            r, g, b, a = rgba_bytes[off : off + 4]
            row_parts.append(f"{r:02x}{g:02x}{b:02x}{a:02x}")
        hex_rows.append("".join(row_parts))

    payload = {
        "schema": 1,
        "tool": "rendering",
        "source_revision": f"faberh2-{map_name}",
        "configuration": {"platform": "win32-x86", "map": map_name},
        "seed": 0,
        "settings": {"width": tw, "height": th, "source_width": width, "source_height": height},
        "records": [
            {
                "tick": frame_idx,
                "camera": "default",
                "inputs": {"map": map_name, "frame": frame_idx},
                "width": tw,
                "height": th,
                "pixels": hex_rows,
            }
        ],
    }
    trace_path.write_text(json.dumps(payload), encoding="utf-8")


def run_map_telemetry(
    game_dir: Path,
    user_dir: Path,
    map_name: str,
    mode: str,
    max_frames: int,
    timeout_s: int = 90,
) -> tuple[int, dict | None, int, list[str]]:
    if user_dir.exists():
        shutil.rmtree(user_dir, ignore_errors=True)
    user_dir.mkdir(parents=True, exist_ok=True)

    cmd = [
        str(ENGINE_EXE),
        "--headless",
        "--game-dir", str(game_dir),
        "--user-dir", str(user_dir),
        "--map", map_name,
        "--mode", mode,
        "--max-frames", str(max_frames),
    ]
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        rc = res.returncode
        combined = (res.stdout or "") + "\n" + (res.stderr or "")
    except subprocess.TimeoutExpired:
        return -1, None, 1, ["TIMEOUT"]

    log_file = user_dir / "openh2.log"
    if log_file.is_file():
        try:
            combined += "\n" + log_file.read_text(encoding="utf-8", errors="replace")
        except Exception:
            pass

    last_frame = None
    err_lines: list[str] = []
    for line in combined.splitlines():
        m = FRAME_RE.search(line)
        if m:
            last_frame = {k: (v if k == "map" else int(v)) for k, v in m.groupdict().items()}
        low = line.lower()
        if any(tok in low for tok in ERROR_TOKENS):
            err_lines.append(line.strip())

    return rc, last_frame, len(err_lines), err_lines


def run_capture_frame(
    game_dir: Path,
    user_dir: Path,
    map_name: str,
    mode: str,
    work_dir: Path,
    compare_ref: Path | None,
    ref_map: str,
    timeout_s: int = 90,
) -> dict:
    if user_dir.exists():
        shutil.rmtree(user_dir, ignore_errors=True)
    user_dir.mkdir(parents=True, exist_ok=True)
    bmp_path = work_dir / f"tmp_{map_name}.bmp"
    if bmp_path.exists():
        bmp_path.unlink()

    cmd = [
        str(ENGINE_EXE),
        "--headless",
        "--game-dir", str(game_dir),
        "--user-dir", str(user_dir),
        "--map", map_name,
        "--mode", mode,
        "--screenshot", str(bmp_path),
        "--screenshot-frame", "90",
        "--max-frames", "95",
    ]
    info: dict = {"map": map_name, "rc": -1, "captured": False, "note": ""}
    trace_path = work_dir / f"tmp_{map_name}_render.json"
    diff_dir = work_dir / f"tmp_{map_name}_diff"
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        info["rc"] = res.returncode
        if not bmp_path.is_file():
            info["note"] = "no BMP emitted (headless mode may skip swapchain readback)"
            return info
        stats, raw_rgba = parse_bmp_stats(bmp_path)
        if not stats or not raw_rgba:
            info["note"] = "unsupported or corrupt BMP header"
            return info
        info["captured"] = True
        info.update(stats)
        if compare_ref and compare_ref.is_file() and map_name == ref_map:
            w, h, rgba = raw_rgba
            write_rendering_trace(trace_path, map_name, 90, w, h, rgba)
            if diff_dir.exists():
                shutil.rmtree(diff_dir, ignore_errors=True)
            cmp = subprocess.run(
                [sys.executable, str(COMPARE_PY), str(compare_ref), str(trace_path), "--out", str(diff_dir)],
                capture_output=True,
                text=True,
            )
            info["compare_rc"] = cmp.returncode
            rep_path = diff_dir / "report.json"
            if rep_path.is_file():
                info["compare_diff"] = json.loads(rep_path.read_text(encoding="utf-8")).get("difference")
    except subprocess.TimeoutExpired:
        info["note"] = "TIMEOUT"
    finally:
        # Global Rule 3: delete temporary BMP/PNG/trace captures immediately.
        if bmp_path.exists():
            bmp_path.unlink(missing_ok=True)
        if trace_path.exists():
            trace_path.unlink(missing_ok=True)
        if diff_dir.exists():
            shutil.rmtree(diff_dir, ignore_errors=True)
    return info


def main() -> int:
    ap = argparse.ArgumentParser(description="Run FaberH2 Visual Parity & Render Telemetry Suite.")
    ap.add_argument("--game-dir", type=Path, default=DEFAULT_GAME_DIR)
    ap.add_argument("--capture-frames", action="store_true", help="Capture frame 90 BMP stats (auto-deleted immediately).")
    ap.add_argument("--compare-reference", type=Path, default=None, help="Optional schema-v1 rendering trace JSON for compare_traces.py.")
    ap.add_argument("--ref-map", default="lockout")
    args = ap.parse_args()

    print("=== 1. Unit Visual Parity Checks (faberh2_tests.exe) ===")
    if not TESTS_EXE.is_file():
        print(f"[FAIL] Missing {TESTS_EXE}")
        return 1
    ut = subprocess.run([str(TESTS_EXE)], capture_output=True, text=True, timeout=60, cwd=str(REPO_ROOT))
    matched = 0
    for line in ut.stdout.splitlines():
        if any(key in line for key in VISUAL_TEST_KEYS):
            print(" ", line.strip())
            matched += 1
    if ut.returncode != 0:
        print(f"[FAIL] faberh2_tests.exe exited {ut.returncode}")
        return ut.returncode
    if matched == 0:
        print("  [WARN] No visual test lines matched output")

    if not args.game_dir.is_dir() or not ENGINE_EXE.is_file():
        print(f"\n[SKIP] Real-map telemetry skipped (game_dir={args.game_dir.is_dir()}, engine={ENGINE_EXE.is_file()})")
        return 0

    work = Path(tempfile.mkdtemp(prefix="faberh2_vis_"))
    any_error = False
    try:
        print(f"\n=== 2. Headless Real-Map Render Telemetry ({args.game_dir}) ===")
        rows: list[tuple[str, int, dict | None, int]] = []
        for map_name, mode, frames in MAP_SCENARIOS:
            mfile = args.game_dir / "maps" / f"{map_name}.map"
            if not mfile.is_file():
                print(f"  [SKIP] {map_name}.map not found in game-dir")
                continue
            print(f"  Running {map_name} ({mode}, {frames} frames)...", flush=True)
            rc, last_f, err_cnt, err_lines = run_map_telemetry(
                args.game_dir, work / f"u_{map_name}", map_name, mode, frames
            )
            rows.append((map_name, rc, last_f, err_cnt))
            if err_cnt > 0:
                any_error = True
                for el in err_lines[:5]:
                    print(f"    [ERR] {el}")

        print("\n=== FaberH2 Real-Map Visual Telemetry Scorecard ===")
        hdr = f"{'Map':<18} {'RC':>3} {'Frames':>6} {'Loaded':>6} {'D3D':>5} {'Tris':>8} {'Sky':>4} {'UI_Q':>5} {'Txt_Q':>5} {'TexUp':>6} {'Errs':>5}"
        print(hdr)
        print("-" * len(hdr))
        for name, rc, f, errs in rows:
            if not f:
                print(f"{name:<18} {rc:>3} (no frame telemetry)")
                continue
            print(
                f"{name:<18} {rc:>3} {f['frame']:>6} {f['loaded']:>6} "
                f"{f['d3d']:>5} {f['tri']:>8} {f['sky']:>4} "
                f"{f['ui_q']:>5} {f['txt_q']:>5} {f['tex_up']:>6} {errs:>5}"
            )

        if args.capture_frames:
            print("\n=== 3. Frame Capture Luminance & Color Check (temp BMPs deleted immediately) ===")
            for map_name, mode, _ in MAP_SCENARIOS:
                mfile = args.game_dir / "maps" / f"{map_name}.map"
                if not mfile.is_file():
                    continue
                cap = run_capture_frame(
                    args.game_dir,
                    work / f"cap_{map_name}",
                    map_name,
                    mode,
                    work,
                    args.compare_reference,
                    args.ref_map,
                )
                if cap["captured"]:
                    msg = (
                        f"  {map_name:<18} {cap['width']}x{cap['height']} "
                        f"black={cap['black_pct']:5.1f}% white={cap['white_pct']:5.1f}% "
                        f"luma={cap['mean_luma']:5.1f} RGB=({cap['mean_r']:.1f},{cap['mean_g']:.1f},{cap['mean_b']:.1f})"
                    )
                    if "compare_rc" in cap:
                        msg += f" | cmp_rc={cap['compare_rc']} diff={cap.get('compare_diff')}"
                    print(msg)
                else:
                    print(f"  {map_name:<18} rc={cap['rc']} {cap['note']}")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    return 1 if any_error else 0


if __name__ == "__main__":
    raise SystemExit(main())
