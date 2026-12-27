#!/usr/bin/env python3
"""Clean-room deterministic trace comparator modeled on OpenH2 m0-comparisons.md.

Supports 5 schema-v1 trace tracks:
  - rendering   (RGBA hex surfaces, produces white-pixel difference mask PNG)
  - audio       (signed PCM16 rows per channel)
  - physics     (bodies, contacts, ray_casts, callbacks)
  - matchmaking (candidates, admission, teams, skill_level, experience)
  - simulation  (random_seed, events, players, objects, ai, scripts, checkpoint)

Exit codes:
  0 = pass      (identical outputs in the aligned window)
  1 = different (report.json written with first diverging tick/field/pixel/sample)
  2 = blocked   (missing, malformed, incompatible inputs, or existing --out dir)
"""

import argparse
import hashlib
import json
import os
import struct
import sys
import zlib
from pathlib import Path

VALID_TOOLS = {"rendering", "audio", "physics", "matchmaking", "simulation"}
MAX_TRACE_BYTES = 64 * 1024 * 1024


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def write_png_rgba(path: Path, width: int, height: int, rgba_bytes: bytes) -> None:
    def chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(rgba_bytes[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    path.write_bytes(png)


def _is_nonblank_str(v) -> bool:
    return isinstance(v, str) and v.strip() != ""


def load_trace(path: Path):
    if not path.is_file():
        return None, f"Missing trace file: {path}"
    if path.stat().st_size > MAX_TRACE_BYTES:
        return None, f"Trace file exceeds 64 MiB limit: {path}"
    try:
        raw_text = path.read_text(encoding="utf-8")
    except Exception as exc:
        return None, f"Failed to read trace file {path}: {exc}"

    def reject_dupes(pairs):
        obj = {}
        for k, v in pairs:
            if k in obj:
                raise ValueError(f"Duplicate JSON key: {k!r}")
            obj[k] = v
        return obj

    def reject_nonfinite(tok):
        raise ValueError(f"Non-finite JSON constant: {tok}")

    try:
        data = json.loads(raw_text, object_pairs_hook=reject_dupes, parse_constant=reject_nonfinite)
    except Exception as exc:
        return None, f"Malformed JSON in {path}: {exc}"

    if not isinstance(data, dict):
        return None, "Trace root must be a JSON object"
    if data.get("schema") != 1:
        return None, f"Unsupported schema version: {data.get('schema')!r}"
    tool = data.get("tool")
    if tool not in VALID_TOOLS:
        return None, f"Invalid tool: {tool!r}"
    if not _is_nonblank_str(data.get("source_revision")):
        return None, "Blank source_revision"
    if not isinstance(data.get("configuration"), dict):
        return None, "Missing configuration object"
    seed = data.get("seed")
    if not isinstance(seed, int) or isinstance(seed, bool) or seed < 0 or seed > 0xFFFFFFFF:
        return None, "Invalid unsigned 32-bit seed"
    if not isinstance(data.get("settings"), dict):
        return None, "Missing settings object"
    records = data.get("records")
    if not isinstance(records, list) or len(records) == 0:
        return None, "Records must be a non-empty list"

    seen = set()
    for rec in records:
        if not isinstance(rec, dict):
            return None, "Record entry must be an object"
        tick = rec.get("tick")
        if not isinstance(tick, int) or isinstance(tick, bool) or tick < 0:
            return None, f"Invalid tick: {tick!r}"
        if not isinstance(rec.get("inputs"), dict) or len(rec["inputs"]) == 0:
            return None, f"Missing or empty inputs at tick {tick}"
        if tool == "rendering":
            cam = rec.get("camera")
            if not _is_nonblank_str(cam):
                return None, f"Blank camera at tick {tick}"
            key = (tick, cam)
        else:
            key = (tick,)
        if key in seen:
            return None, f"Duplicate record key {key}"
        seen.add(key)

    return data, None


def _compare_values(a, b, path_prefix="$"):
    if type(a) is not type(b):
        return {"field": path_prefix, "reference": a, "candidate": b}
    if isinstance(a, dict):
        ak, bk = sorted(a.keys()), sorted(b.keys())
        if ak != bk:
            return {"field": path_prefix, "reference_keys": ak, "candidate_keys": bk}
        for k in ak:
            diff = _compare_values(a[k], b[k], f"{path_prefix}.{k}")
            if diff is not None:
                return diff
        return None
    if isinstance(a, list):
        if len(a) != len(b):
            return {"field": f"{path_prefix}.length", "reference": len(a), "candidate": len(b)}
        for i, (va, vb) in enumerate(zip(a, b)):
            diff = _compare_values(va, vb, f"{path_prefix}[{i}]")
            if diff is not None:
                return diff
        return None
    if a != b:
        return {"field": path_prefix, "reference": a, "candidate": b}
    return None


def _compare_surface(name: str, sa: dict, sb: dict, out_dir: Path | None):
    for side, s in (("reference", sa), ("candidate", sb)):
        if not isinstance(s, dict):
            return None, f"Surface {name} ({side}) is not an object"
        w, h, hx = s.get("width"), s.get("height"), s.get("rgba")
        if not isinstance(w, int) or w <= 0 or not isinstance(h, int) or h <= 0 or not isinstance(hx, str):
            return None, f"Invalid dimensions or rgba in surface {name} ({side})"
        if len(hx) != w * h * 8:
            return None, f"Surface {name} ({side}) rgba hex length mismatch"
    if sa["width"] != sb["width"] or sa["height"] != sb["height"]:
        return {
            "surface": name,
            "reason": "dimension_mismatch",
            "reference": [sa["width"], sa["height"]],
            "candidate": [sb["width"], sb["height"]],
        }, None
    w, h = sa["width"], sa["height"]
    try:
        ba = bytes.fromhex(sa["rgba"])
        bb = bytes.fromhex(sb["rgba"])
    except ValueError as exc:
        return None, f"Invalid hex in surface {name}: {exc}"
    if ba == bb:
        return None, None
    mask = bytearray(w * h * 4)
    changed = 0
    min_x, min_y, max_x, max_y = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            off = (y * w + x) * 4
            if ba[off : off + 4] != bb[off : off + 4]:
                changed += 1
                mask[off : off + 4] = b"\xff\xff\xff\xff"
                if x < min_x: min_x = x
                if y < min_y: min_y = y
                if x > max_x: max_x = x
                if y > max_y: max_y = y
            else:
                mask[off : off + 4] = b"\x00\x00\x00\xff"
    mask_name = None
    if out_dir is not None:
        mask_name = "difference.png"
        write_png_rgba(out_dir / mask_name, w, h, bytes(mask))
    return {
        "surface": name,
        "changed_pixels": changed,
        "bounds": [min_x, min_y, max_x, max_y],
        "mask_png": mask_name,
    }, None


def compare_traces(ref_path: Path, cand_path: Path, out_dir: Path | None):
    ref, err = load_trace(ref_path)
    if err:
        return 2, {"status": "blocked", "reason": err}
    cand, err = load_trace(cand_path)
    if err:
        return 2, {"status": "blocked", "reason": err}

    if ref["tool"] != cand["tool"]:
        return 2, {"status": "blocked", "reason": f"Tool mismatch: {ref['tool']} vs {cand['tool']}"}
    if ref["seed"] != cand["seed"]:
        return 2, {"status": "blocked", "reason": f"Seed mismatch: {ref['seed']} vs {cand['seed']}"}
    if ref["settings"] != cand["settings"]:
        return 2, {"status": "blocked", "reason": "Settings mismatch between reference and candidate"}

    tool = ref["tool"]
    key_fn = (lambda r: (r["tick"], r["camera"])) if tool == "rendering" else (lambda r: (r["tick"],))
    ref_map = {key_fn(r): r for r in ref["records"]}
    cand_map = {key_fn(r): r for r in cand["records"]}
    if sorted(ref_map.keys()) != sorted(cand_map.keys()):
        return 2, {"status": "blocked", "reason": "Record ticks/cameras do not align"}

    base_report = {
        "schema": 1,
        "tool": tool,
        "reference": {"path": str(ref_path), "sha256": sha256_file(ref_path), "source_revision": ref["source_revision"]},
        "candidate": {"path": str(cand_path), "sha256": sha256_file(cand_path), "source_revision": cand["source_revision"]},
    }

    for key in sorted(ref_map.keys()):
        ra, rb = ref_map[key], cand_map[key]
        if ra["inputs"] != rb["inputs"]:
            return 2, {"status": "blocked", "reason": f"Input mismatch at {key}"}

        if tool == "rendering":
            da = ra.get("draw_state", [])
            db = rb.get("draw_state", [])
            ds_diff = _compare_values(da, db, "draw_state")
            if ds_diff is not None:
                base_report.update({"status": "different", "difference": {"tick": ra["tick"], "camera": ra["camera"], **ds_diff}})
                return 1, base_report
            ta, tb = ra.get("targets", {}), rb.get("targets", {})
            if sorted(ta.keys()) != sorted(tb.keys()):
                return 2, {"status": "blocked", "reason": f"Render target set mismatch at {key}"}
            for tname in sorted(ta.keys()):
                sdiff, serr = _compare_surface(tname, ta[tname], tb[tname], out_dir)
                if serr:
                    return 2, {"status": "blocked", "reason": serr}
                if sdiff is not None:
                    base_report.update({"status": "different", "difference": {"tick": ra["tick"], "camera": ra["camera"], **sdiff}})
                    return 1, base_report
            if "presented" in ra or "presented" in rb:
                sdiff, serr = _compare_surface("presented", ra.get("presented"), rb.get("presented"), out_dir)
                if serr:
                    return 2, {"status": "blocked", "reason": serr}
                if sdiff is not None:
                    base_report.update({"status": "different", "difference": {"tick": ra["tick"], "camera": ra["camera"], **sdiff}})
                    return 1, base_report
        elif tool == "audio":
            sa, sb = ra.get("samples", []), rb.get("samples", [])
            channels = ref["settings"].get("channels", [])
            if not isinstance(sa, list) or not isinstance(sb, list) or len(sa) != len(sb):
                return 2, {"status": "blocked", "reason": f"Audio sample row mismatch at tick {ra['tick']}"}
            for ch_idx, ch_name in enumerate(channels):
                first = None
                last = None
                first_vals = None
                for i in range(len(sa)):
                    va, vb = sa[i][ch_idx], sb[i][ch_idx]
                    if va != vb:
                        if first is None:
                            first = i
                            first_vals = (va, vb)
                        last = i
                    elif first is not None:
                        break
                if first is not None:
                    base_report.update({
                        "status": "different",
                        "difference": {
                            "tick": ra["tick"],
                            "channel": ch_name,
                            "sample_start": first,
                            "sample_end": last,
                            "reference_first": first_vals[0],
                            "candidate_first": first_vals[1],
                        },
                    })
                    return 1, base_report
        else:
            oa = {k: v for k, v in ra.items() if k not in ("tick", "inputs", "host_address", "padding")}
            ob = {k: v for k, v in rb.items() if k not in ("tick", "inputs", "host_address", "padding")}
            diff = _compare_values(oa, ob, "$")
            if diff is not None:
                base_report.update({"status": "different", "difference": {"tick": ra["tick"], **diff}})
                return 1, base_report

    base_report["status"] = "pass"
    return 0, base_report


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Compare two schema-v1 OpenH2 traces.")
    ap.add_argument("reference", type=Path)
    ap.add_argument("candidate", type=Path)
    ap.add_argument("--out", type=Path, default=None, help="New output directory for report.json / difference.png")
    args = ap.parse_args(argv)

    out_dir = args.out
    if out_dir is not None:
        if out_dir.exists():
            print(f"blocked: output directory already exists: {out_dir}", file=sys.stderr)
            return 2
        try:
            out_dir.mkdir(parents=True, exist_ok=False)
        except Exception as exc:
            print(f"blocked: cannot create output directory: {exc}", file=sys.stderr)
            return 2

    code, report = compare_traces(args.reference, args.candidate, out_dir)
    if out_dir is not None:
        (out_dir / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    else:
        print(json.dumps(report, indent=2))
    return code


if __name__ == "__main__":
    sys.exit(main())
