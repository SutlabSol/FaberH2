#!/usr/bin/env python3
"""Live retail Xbox Halo 2 TU1.5 (xemu) vehicle, grenade & camera physics benchmark.

Uses Havok-aware GDB teleport (never blind-walks from spawn) with strict
post-teleport verification and incremental JSON saving after every trial.
"""
from __future__ import annotations

import argparse
import ctypes
import json
import math
import struct
import sys
import time
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from xemu_parity_oracle import GdbClient, find_xemu_hwnd

# Verified TU1.5 Xbox RAM addresses (from live xemu s_data_array scan)
PLAYERS_ADDR = 0x82D499F0
OBJECTS_ADDR = 0x82D83EB4

# Verified TU1.5 datum offsets
PLAYER_UNIT_INDEX_OFF = 0x2C
OBJ_DEF_INDEX_OFF = 0x00
OBJ_PARENT_OFF = 0x14
OBJ_POS_OFF = 0x64
OBJ_FWD_OFF = 0x70
OBJ_UP_OFF = 0x7C
OBJ_VEL_OFF = 0x88
OBJ_ANGVEL_OFF = 0x94

OBJ_TYPE_BIPED = 0
OBJ_TYPE_VEHICLE = 1
OBJ_TYPE_PROJECTILE = 5
OBJ_TYPE_CRATE = 11

# Verified Coagulation TU1.5 vehicle definition indices
VEH_DEFS: dict[str, int] = {
    "warthog": 0xE75A05E5,
    "ghost": 0xE87306FE,
    "banshee": 0xE9080793,
}

# Win32 PostMessageW key helper (feeds xemu SDL port1='keyboard' without stealing focus)
_VK_MAP: dict[str, tuple[int, bool]] = {
    "ret": (0x0D, False),
    "a": (0x41, False),
    "b": (0x42, False),
    "x": (0x58, False),
    "y": (0x59, False),
    "e": (0x45, False),
    "d": (0x44, False),
    "s": (0x53, False),
    "f": (0x46, False),
    "i": (0x49, False),
    "k": (0x4B, False),
    "j": (0x4A, False),
    "l": (0x4C, False),
    "u": (0x55, False),
    "w": (0x57, False),
    "o": (0x4F, False),
    "down": (0x28, True),
    "up": (0x26, True),
    "left": (0x25, True),
    "right": (0x27, True),
}
_USER32 = ctypes.windll.user32


def qmp_key(hwnd: int, qcode: str, down: bool) -> None:
    vk, ext = _VK_MAP[qcode]
    scan = _USER32.MapVirtualKeyW(vk, 0)
    lp = 1 | (scan << 16)
    if ext:
        lp |= 1 << 24
    if not down:
        lp |= (1 << 30) | (1 << 31)
    _USER32.PostMessageW(hwnd, 0x0100 if down else 0x0101, vk, lp)


def qmp_tap(hwnd: int, qcode: str, hold_s: float = 0.14, wait_after_s: float = 0.45) -> None:
    qmp_key(hwnd, qcode, True)
    time.sleep(hold_s)
    qmp_key(hwnd, qcode, False)
    time.sleep(wait_after_s)


def release_all_keys(hwnd: int) -> None:
    for k in ("e", "d", "s", "f", "j", "l", "i", "k", "w", "x", "a", "o", "down", "up", "left", "right"):
        qmp_key(hwnd, k, False)


def _is_xbox_ram_ptr(val: int) -> bool:
    return (0x00010000 <= val < 0x04000000) or (0x80000000 <= val < 0x84000000)


def read_xbox_mem(gdb: GdbClient, addr: int, size: int) -> bytes:
    """Read Xbox RAM handling both kernel (0x80xxxxxx) and user-heap (0x00xxxxxx) VAs."""
    try:
        data = gdb.read_mem(addr, size)
        if data and len(data) == size:
            return data
    except Exception:
        pass
    if 0x00010000 <= addr < 0x04000000:
        return gdb.read_mem(addr | 0x80000000, size)
    raise RuntimeError(f"read_xbox_mem failed at {addr:#x} size={size}")


def write_xbox_f32s(gdb: GdbClient, addr: int, vals: list[float]) -> None:
    """Write float32 list handling both kernel (0x80xxxxxx) and user-heap (0x00xxxxxx) VAs."""
    try:
        gdb.write_f32s(addr, vals)
        return
    except Exception:
        pass
    if 0x00010000 <= addr < 0x04000000:
        gdb.write_f32s(addr | 0x80000000, vals)
        return
    raise RuntimeError(f"write_xbox_f32s failed at {addr:#x}")


def parse_data_array_safe(gdb: GdbClient, addr: int) -> tuple[str, int, int, int, int]:
    """Read s_data_array (Halo 2 Xbox layout)."""
    raw = gdb.read_mem(addr, 0x4C)
    name = raw[0:32].split(b"\x00", 1)[0].decode("ascii", errors="ignore")
    max_count, elem_size = struct.unpack_from("<II", raw, 0x20)
    data_ptr = struct.unpack_from("<I", raw, 0x44)[0]
    count = struct.unpack_from("<H", raw, 0x3A)[0]
    if not _is_xbox_ram_ptr(data_ptr):
        data_ptr = struct.unpack_from("<I", raw, 0x40)[0]
    if not _is_xbox_ram_ptr(data_ptr):
        for off in range(0x28, 0x4C, 4):
            val = struct.unpack_from("<I", raw, off)[0]
            if _is_xbox_ram_ptr(val):
                data_ptr = val
                break
    return name, max_count, elem_size, count, data_ptr


def find_havok_components_array(gdb: GdbClient) -> tuple[int, int, int, int, int] | None:
    """Dynamically locate g_havok_component_data ('havok components' s_data_array) in Xbox RAM."""
    needle = b"havok components\x00"
    chunk = 0x10000
    ranges = [(0x80000000, 0x84000000)]
    for start, end in ranges:
        addr = start
        prev_tail = b""
        while addr < end:
            sz = min(chunk, end - addr)
            try:
                buf = gdb.read_mem(addr, sz)
            except Exception:
                prev_tail = b""
                addr += sz
                continue
            hay = prev_tail + buf
            base = addr - len(prev_tail)
            pos = 0
            while True:
                idx = hay.find(needle, pos)
                if idx < 0:
                    break
                cand = base + idx
                try:
                    name, max_count, elem_size, count, data_ptr = parse_data_array_safe(gdb, cand)
                    print(
                        f"  RAW HIT 'havok components' @ {cand:#x}: name={name!r} max={max_count} "
                        f"esz={elem_size} cnt={count} data={data_ptr:#x}",
                        flush=True,
                    )
                    if (
                        name == "havok components"
                        and 8 <= max_count <= 4096
                        and 0x40 <= elem_size <= 0x1000
                        and _is_xbox_ram_ptr(data_ptr)
                    ):
                        return cand, max_count, elem_size, count, data_ptr
                except Exception as exc:
                    print(f"  RAW HIT 'havok components' @ {cand:#x}: parse err {exc}", flush=True)
                pos = idx + 1
            prev_tail = buf[-32:]
            addr += sz
    return None


def _scan_and_patch_triplets(
    gdb: GdbClient,
    addr: int,
    size: int,
    px: float,
    py: float,
    pz: float,
    tx: float,
    ty: float,
    tz: float,
    patched: list[tuple[int, list[float], list[float]]],
    seen_addrs: set[int],
    label: str,
) -> None:
    if not _is_xbox_ram_ptr(addr) or size < 12 or size > 0x1000:
        return
    try:
        raw = read_xbox_mem(gdb, addr, size)
    except Exception:
        return
    for off in range(0, size - 11, 4):
        target_addr = addr + off
        if target_addr in seen_addrs:
            continue
        fx, fy, fz = struct.unpack_from("<3f", raw, off)
        if not (math.isfinite(fx) and math.isfinite(fy) and math.isfinite(fz)):
            continue
        if abs(fx - px) < 0.15 and abs(fy - py) < 0.15 and abs(fz - pz) < 1.5:
            dz_off = fz - pz
            new_xyz = [tx, ty, tz + dz_off]
            write_xbox_f32s(gdb, target_addr, new_xyz)
            seen_addrs.add(target_addr)
            patched.append((target_addr, [round(fx, 4), round(fy, 4), round(fz, 4)], [round(v, 4) for v in new_xyz]))


def _find_exact_xy_hits(gdb: GdbClient, px: float, py: float, start: int = 0x82D00000, end: int = 0x83400000) -> list[int]:
    """Scan 0x82D00000..0x83400000 (7 MB) for exact little-endian (px, py) float32 pair."""
    xy_b = struct.pack("<2f", px, py)
    chunk = 0x10000
    hits: list[int] = []
    prev_tail = b""
    addr = start
    while addr < end:
        sz = min(chunk, end - addr)
        try:
            buf = gdb.read_mem(addr, sz)
        except Exception:
            prev_tail = b""
            addr += sz
            continue
        hay = prev_tail + buf
        base = addr - len(prev_tail)
        pos = 0
        while True:
            idx = hay.find(xy_b, pos)
            if idx < 0:
                break
            hit_addr = base + idx
            if (hit_addr & 3) == 0 and hit_addr not in hits:
                hits.append(hit_addr)
            pos = idx + 4
        prev_tail = buf[-8:]
        addr += sz
    return hits


def teleport_biped_havok(
    gdb: GdbClient,
    biped_slot: int,
    target_xyz: tuple[float, float, float],
    wait_s: float = 0.45,
) -> dict[str, Any]:
    """Teleport player biped atomically via exact (px, py) RAM scan covering biped_datum + hkRigidBody."""
    tx, ty, tz = target_xyz
    patched: list[tuple[int, list[float], list[float]]] = []
    seen_addrs: set[int] = set()
    diag: dict[str, Any] = {
        "target": [round(tx, 3), round(ty, 3), round(tz, 3)],
        "xy_hits": [],
        "n_patched": 0,
        "ok": False,
    }

    gdb.pause()
    try:
        p0 = get_object_by_slot(gdb, biped_slot)
        if not p0:
            diag["error"] = "biped missing"
            return diag
        px, py, pz = p0["pos"]
        handle = p0["handle"]
        dptr = p0["datum_ptr"]
        dsz = max(0x100, min(0x600, p0["data_size"] or 0x200))
        diag["before"] = [round(px, 3), round(py, 3), round(pz, 3)]
        diag["biped_handle"] = f"{handle:#x}"
        diag["biped_dptr"] = f"{dptr:#x}"

        # 1. Exact (px, py) scan across 0x82D00000..0x83400000 (hits biped_datum + 0x82f42704 hkTransform/hkRigidBody)
        xy_hits = _find_exact_xy_hits(gdb, px, py)
        diag["xy_hits"] = [f"{a:#x}" for a in xy_hits]

        # 2. Patch biped_datum
        _scan_and_patch_triplets(gdb, dptr, dsz, px, py, pz, tx, ty, tz, patched, seen_addrs, "biped")

        # 3. Patch ±0x200 window around every exact (px, py) hit (covers hkSweptTransform m_centerOfMass0/1, phantom, etc.)
        for hit_addr in xy_hits:
            win_start = max(0x82D00000, (hit_addr - 0x200) & ~3)
            _scan_and_patch_triplets(gdb, win_start, 0x400, px, py, pz, tx, ty, tz, patched, seen_addrs, f"hit@{hit_addr:#x}")

        # 4. Always zero translational & angular velocity
        write_xbox_f32s(gdb, dptr + OBJ_VEL_OFF, [0.0, 0.0, 0.0])
        write_xbox_f32s(gdb, dptr + OBJ_ANGVEL_OFF, [0.0, 0.0, 0.0])
    finally:
        gdb.resume()

    diag["n_patched"] = len(patched)
    diag["patched_sample"] = [
        {"addr": f"{a:#x}", "old": o, "new": n} for a, o, n in patched[:24]
    ]

    time.sleep(wait_s)
    gdb.pause()
    try:
        after = get_object_by_slot(gdb, biped_slot)
    finally:
        gdb.resume()
    if not after:
        diag["error"] = "biped missing after resume"
        return diag
    ax, ay, az = after["pos"]
    dist = math.hypot(ax - tx, ay - ty)
    diag["after"] = [round(ax, 3), round(ay, 3), round(az, 3)]
    diag["dist_2d"] = round(dist, 3)
    diag["ok"] = dist < 1.5
    return diag


def read_object_state(gdb: GdbClient, datum_ptr: int) -> dict[str, Any]:
    raw = gdb.read_mem(datum_ptr, 0xA0)
    def_idx = struct.unpack_from("<I", raw, OBJ_DEF_INDEX_OFF)[0]
    parent_idx = struct.unpack_from("<i", raw, OBJ_PARENT_OFF)[0]
    pos = struct.unpack_from("<3f", raw, OBJ_POS_OFF)
    fwd = struct.unpack_from("<3f", raw, OBJ_FWD_OFF)
    up = struct.unpack_from("<3f", raw, OBJ_UP_OFF)
    vel = struct.unpack_from("<3f", raw, OBJ_VEL_OFF)
    ang = struct.unpack_from("<3f", raw, OBJ_ANGVEL_OFF)
    return {
        "datum_ptr": datum_ptr,
        "def_idx": def_idx,
        "parent": parent_idx,
        "pos": list(pos),
        "fwd": list(fwd),
        "up": list(up),
        "vel": list(vel),
        "ang": list(ang),
    }


def list_objects(gdb: GdbClient, want_types: set[int] | None = None) -> list[dict[str, Any]]:
    name, max_count, elem_size, _count, data_ptr = parse_data_array_safe(gdb, OBJECTS_ADDR)
    if name != "object" or elem_size != 12 or max_count == 0 or max_count > 4096:
        raise RuntimeError(f"Unexpected object array header: name={name!r} max={max_count} esz={elem_size} ptr={data_ptr:#x}")
    n_read = min(max_count, 512)
    tbl = gdb.read_mem(data_ptr, n_read * 12)
    out: list[dict[str, Any]] = []
    for i in range(n_read):
        salt, flags, otype, _cluster, dsz, dptr = struct.unpack_from("<HBBHHI", tbl, i * 12)
        if salt == 0 or not _is_xbox_ram_ptr(dptr):
            continue
        if want_types is not None and otype not in want_types:
            continue
        st = read_object_state(gdb, dptr)
        st["slot"] = i
        st["salt"] = salt
        st["handle"] = (salt << 16) | i
        st["type"] = otype
        st["flags"] = flags
        st["data_size"] = dsz
        out.append(st)
    return out


def get_player0_unit_slot(gdb: GdbClient) -> tuple[int, int]:
    name, _max_count, _elem_size, _count, data_ptr = parse_data_array_safe(gdb, PLAYERS_ADDR)
    if name != "players" or not _is_xbox_ram_ptr(data_ptr):
        raise RuntimeError(f"Unexpected players array header: name={name!r} ptr={data_ptr:#x}")
    raw = gdb.read_mem(data_ptr, 0x40)
    unit_handle = struct.unpack_from("<I", raw, PLAYER_UNIT_INDEX_OFF)[0]
    unit_slot = unit_handle & 0xFFFF
    return unit_handle, unit_slot


def get_object_by_slot(gdb: GdbClient, slot: int) -> dict[str, Any] | None:
    _name, max_count, _esz, _cnt, data_ptr = parse_data_array_safe(gdb, OBJECTS_ADDR)
    if slot < 0 or slot >= max_count:
        return None
    ent = gdb.read_mem(data_ptr + slot * 12, 12)
    salt, flags, otype, _cluster, dsz, dptr = struct.unpack("<HBBHHI", ent)
    if salt == 0 or not _is_xbox_ram_ptr(dptr):
        return None
    st = read_object_state(gdb, dptr)
    st["slot"] = slot
    st["salt"] = salt
    st["handle"] = (salt << 16) | slot
    st["type"] = otype
    st["flags"] = flags
    st["data_size"] = dsz
    return st


def v_mag(v: list[float] | tuple[float, ...]) -> float:
    return math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])


def v_mag2d(v: list[float] | tuple[float, ...]) -> float:
    return math.sqrt(v[0] * v[0] + v[1] * v[1])


def yaw_of(fwd: list[float]) -> float:
    return math.atan2(fwd[1], fwd[0])


def unwrap_angle_diff(a: float, b: float) -> float:
    d = b - a
    while d > math.pi:
        d -= 2.0 * math.pi
    while d < -math.pi:
        d += 2.0 * math.pi
    return d


def sample_for(
    gdb: GdbClient,
    hwnd: int,
    datum_ptr: int,
    duration_s: float,
    period_s: float = 0.033,
    extra_keys_down: list[str] | None = None,
) -> list[dict[str, Any]]:
    samples: list[dict[str, Any]] = []
    if extra_keys_down:
        for k in extra_keys_down:
            qmp_key(hwnd, k, True)
    t0 = time.monotonic()
    next_t = t0
    try:
        while True:
            now = time.monotonic()
            t_rel = now - t0
            if t_rel > duration_s:
                break
            gdb.pause()
            try:
                st = read_object_state(gdb, datum_ptr)
            finally:
                gdb.resume()
            st["t"] = round(t_rel, 4)
            samples.append(st)
            next_t += period_s
            sleep_s = next_t - time.monotonic()
            if sleep_s > 0.002:
                time.sleep(sleep_s)
    finally:
        if extra_keys_down:
            for k in extra_keys_down:
                qmp_key(hwnd, k, False)
    return samples


def summarize_rest(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if not samples:
        return {}
    zs = [s["pos"][2] for s in samples]
    return {
        "z_mean": round(sum(zs) / len(zs), 4),
        "dz_pp": round(max(zs) - min(zs), 5),
        "max_vel": round(max(v_mag(s["vel"]) for s in samples), 4),
        "n_samples": len(samples),
    }


def summarize_straight(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if not samples:
        return {}

    def speed_at(target_t: float) -> float:
        best = min(samples, key=lambda s: abs(s["t"] - target_t))
        return round(v_mag2d(best["vel"]), 4)

    z0 = samples[0]["pos"][2]
    max_v = max(v_mag2d(s["vel"]) for s in samples)
    max_v3 = max(v_mag(s["vel"]) for s in samples)
    max_dz = max(s["pos"][2] - z0 for s in samples)
    min_dz = min(s["pos"][2] - z0 for s in samples)
    p0 = samples[0]["pos"]
    p1 = samples[-1]["pos"]
    dist = math.hypot(p1[0] - p0[0], p1[1] - p0[1])
    return {
        "v_0p5": speed_at(0.5),
        "v_1p0": speed_at(1.0),
        "v_2p0": speed_at(2.0),
        "v_end": round(v_mag2d(samples[-1]["vel"]), 4),
        "v_max_2d": round(max_v, 4),
        "v_max_3d": round(max_v3, 4),
        "dz_max": round(max_dz, 4),
        "dz_min": round(min_dz, 4),
        "dist_2d": round(dist, 4),
        "n_samples": len(samples),
    }


def summarize_coast(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if len(samples) < 2:
        return {}
    v0 = v_mag2d(samples[0]["vel"])
    stop_t = None
    for s in samples:
        if v_mag2d(s["vel"]) < 0.08:
            stop_t = s["t"]
            break
    ref = next((s for s in samples if s["t"] >= 0.45), samples[-1])
    dt = max(ref["t"] - samples[0]["t"], 1e-3)
    decel = (v_mag2d(ref["vel"]) - v0) / dt
    return {
        "v_start": round(v0, 4),
        "v_end": round(v_mag2d(samples[-1]["vel"]), 4),
        "decel_0p5s": round(decel, 4),
        "stop_time_s": round(stop_t, 3) if stop_t is not None else -1.0,
        "n_samples": len(samples),
    }


def summarize_turn(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if len(samples) < 3:
        return {}
    total_yaw = 0.0
    rates = []
    max_roll_deg = 0.0
    speeds = []
    for i in range(1, len(samples)):
        dt_i = max(samples[i]["t"] - samples[i - 1]["t"], 1e-3)
        dy = unwrap_angle_diff(yaw_of(samples[i - 1]["fwd"]), yaw_of(samples[i]["fwd"]))
        total_yaw += dy
        rates.append(dy / dt_i)
    for s in samples:
        uz = max(-1.0, min(1.0, s["up"][2]))
        roll = math.degrees(math.acos(uz))
        if roll > max_roll_deg:
            max_roll_deg = roll
        speeds.append(v_mag2d(s["vel"]))
    dt = max(samples[-1]["t"] - samples[0]["t"], 1e-3)
    mean_r = sum(rates) / len(rates) if rates else 0.0
    var_r = sum((r - mean_r) ** 2 for r in rates) / len(rates) if rates else 0.0
    return {
        "total_yaw_rad": round(total_yaw, 4),
        "avg_yaw_rate_rad_s": round(total_yaw / dt, 4),
        "yaw_rate_stddev_rad_s": round(math.sqrt(var_r), 4),
        "avg_speed_2d": round(sum(speeds) / len(speeds), 4),
        "max_roll_deg": round(max_roll_deg, 3),
        "n_samples": len(samples),
    }


def summarize_post_exit(samples: list[dict[str, Any]]) -> dict[str, Any]:
    if not samples:
        return {}
    zs = [s["pos"][2] for s in samples]
    return {
        "max_vel": round(max(v_mag(s["vel"]) for s in samples), 4),
        "dz_pp": round(max(zs) - min(zs), 5),
        "max_angvel": round(max(v_mag(s["ang"]) for s in samples), 4),
        "end_vel": round(v_mag(samples[-1]["vel"]), 4),
        "n_samples": len(samples),
    }


def summarize_grenade(samples: list[dict[str, Any]]) -> dict[str, Any]:
    live = [s for s in samples if "vel" in s]
    if not live:
        return {"seen": False}
    # Use the first sample after hand release (avoiding in-hand zero-vel frame)
    rel_idx = next((i for i, s in enumerate(live) if v_mag(s["vel"]) > 1.0), 0)
    live_rel = live[rel_idx:]
    v0 = live_rel[0]["vel"]
    p0 = live_rel[0]["pos"]
    t_rel0 = live_rel[0]["t"]
    peak_z = max(s["pos"][2] for s in live_rel)
    p_end = live_rel[-1]["pos"]
    t_end = samples[-1]["t"]
    bounce_t = -1.0
    bounce_ratio = 0.0
    for i in range(1, len(live_rel)):
        vz_prev = live_rel[i - 1]["vel"][2]
        vz_cur = live_rel[i]["vel"][2]
        if vz_prev < -0.8 and vz_cur > 0.2:
            bounce_t = live_rel[i]["t"] - t_rel0
            bounce_ratio = vz_cur / (-vz_prev)
            break
    return {
        "seen": True,
        "v0_3d": round(v_mag(v0), 4),
        "v0_2d": round(v_mag2d(v0), 4),
        "v0_z": round(v0[2], 4),
        "first_bounce_t_s": round(bounce_t, 4),
        "bounce_rebound_ratio": round(bounce_ratio, 4),
        "fuse_s": round(t_end - t_rel0, 4),
        "fuse_ticks_est": round((t_end - t_rel0) * 30.0, 1),
        "dist_2d": round(math.hypot(p_end[0] - p0[0], p_end[1] - p0[1]), 4),
        "peak_dz": round(peak_z - p0[2], 4),
        "release_idx": rel_idx,
        "n_samples": len(live_rel),
    }


def save_json(path_str: str, data: dict[str, Any]) -> None:
    if not path_str:
        return
    p = Path(path_str)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(data, indent=2), encoding="utf-8")


def navigate_to_coagulation(hwnd: int, gdb: GdbClient) -> bool:
    print("Navigating xemu from CHOOSE PROFILE -> Split Screen -> Coagulation Slayer...", flush=True)
    release_all_keys(hwnd)
    time.sleep(0.2)
    qmp_tap(hwnd, "a", 0.16, 1.8)       # Select Default profile
    qmp_tap(hwnd, "a", 0.16, 2.5)       # Sign-in offline dialog / Main menu
    qmp_tap(hwnd, "down", 0.14, 0.5)    # Main menu: down to Xbox Live
    qmp_tap(hwnd, "down", 0.14, 0.5)    # Main menu: down to Split Screen
    qmp_tap(hwnd, "a", 0.16, 2.5)       # Enter 4-way sign-in
    qmp_tap(hwnd, "a", 0.16, 2.5)       # Enter Pregame Lobby
    qmp_tap(hwnd, "a", 0.16, 9.0)       # Start Game -> wait for Coagulation load
    for attempt in range(15):
        try:
            gdb.pause()
            _uh, uslot = get_player0_unit_slot(gdb)
            objs = list_objects(gdb, {OBJ_TYPE_VEHICLE})
            gdb.resume()
            if uslot != 0xFFFF and len(objs) >= 6:
                print(f"In Coagulation! player0_unit_slot={uslot}, vehicles={len(objs)}", flush=True)
                return True
        except Exception:
            try:
                gdb.resume()
            except Exception:
                pass
        time.sleep(1.0)
    print("WARNING: timed out waiting for Coagulation vehicles", flush=True)
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--scan", action="store_true", help="Scan live players, vehicles & havok components")
    ap.add_argument("--navigate", action="store_true", help="Navigate menus into Coagulation Slayer")
    ap.add_argument("--run", action="store_true", help="Run biped turn, grenade & vehicle trials (teleport-only)")
    ap.add_argument("--out", default="", help="Output JSON path (saved incrementally after each trial)")
    ap.add_argument("--gdb-port", type=int, default=1234)
    args = ap.parse_args()

    hwnd = find_xemu_hwnd()
    if not hwnd:
        print("ERROR: xemu window not found", file=sys.stderr, flush=True)
        return 1
    gdb = GdbClient("127.0.0.1", args.gdb_port, timeout=12.0)
    gdb.resume()
    time.sleep(0.25)

    try:
        if args.navigate:
            if not navigate_to_coagulation(hwnd, gdb):
                return 4

        gdb.pause()
        try:
            uh, uslot = get_player0_unit_slot(gdb)
            p0 = get_object_by_slot(gdb, uslot)
            vehs = list_objects(gdb, {OBJ_TYPE_VEHICLE})
        finally:
            gdb.resume()

        print(f"PLAYER0 handle={uh:#x} slot={uslot} pos={p0['pos'] if p0 else None}", flush=True)

        if args.scan:
            print(f"VEHICLES ({len(vehs)}):", flush=True)
            for v in vehs:
                print(
                    f"  slot={v['slot']:3d} def={v['def_idx']:#x} par={v['parent']:#x} "
                    f"pos=({v['pos'][0]:.2f},{v['pos'][1]:.2f},{v['pos'][2]:.2f})",
                    flush=True,
                )
            return 0

        if not args.run:
            return 0
        if not p0:
            print("ERROR: player0 biped not found", file=sys.stderr, flush=True)
            return 2

        result: dict[str, Any] = {
            "source": "xemu_tu15_retail",
            "map": "coagulation",
            "player0_start": p0,
            "biped_turn": {},
            "frag_grenade": {},
            "vehicles": {},
            "teleport_diags": [],
        }
        save_json(args.out, result)

        # Stage 1: Biped right-stick camera turn (1.5s, 30 Hz sampling)
        print("--- Stage 1: Biped turn (RS +X for 1.5s) ---", flush=True)
        bt_samples = sample_for(gdb, hwnd, p0["datum_ptr"], 1.5, 0.033, ["l"])
        result["biped_turn"] = summarize_turn(bt_samples)
        print(f"  BIPED_TURN: {result['biped_turn']}", flush=True)
        save_json(args.out, result)

        # Stage 2: Frag grenade throw (W = LT)
        print("--- Stage 2: Frag grenade (W = LT) ---", flush=True)
        gdb.pause()
        try:
            before_projs = {o["slot"] for o in list_objects(gdb, {OBJ_TYPE_PROJECTILE})}
        finally:
            gdb.resume()
        qmp_tap(hwnd, "w", 0.12, 0.03)
        t0 = time.monotonic()
        proj_slot = None
        proj_ptr = None
        proj_samples: list[dict[str, Any]] = []
        while time.monotonic() - t0 < 3.0:
            gdb.pause()
            try:
                if proj_slot is None:
                    for o in list_objects(gdb, {OBJ_TYPE_PROJECTILE}):
                        if o["slot"] not in before_projs:
                            proj_slot = o["slot"]
                            proj_ptr = o["datum_ptr"]
                            break
                if proj_ptr is not None:
                    st = get_object_by_slot(gdb, proj_slot)
                    if st is None:
                        proj_samples.append({"gone": True, "t": round(time.monotonic() - t0, 4)})
                        break
                    st["t"] = round(time.monotonic() - t0, 4)
                    proj_samples.append(st)
            finally:
                gdb.resume()
            time.sleep(0.033)
        result["frag_grenade"] = summarize_grenade(proj_samples)
        print(f"  FRAG_GRENADE: {result['frag_grenade']}", flush=True)
        save_json(args.out, result)

        # Stage 3: Vehicles (Warthog, Ghost, Banshee) — teleport-only, ZERO blind walking!
        center_x, center_y = 68.0, -120.0
        for label, want_def in VEH_DEFS.items():
            # Pick the matching vehicle closest to south base (88, -165)
            cands = [v for v in vehs if v["def_idx"] == want_def]
            if not cands:
                print(f"--- Skipping {label}: def {want_def:#x} not found ---", flush=True)
                result["vehicles"][label] = {"found": False}
                save_json(args.out, result)
                continue
            v = min(cands, key=lambda o: math.hypot(o["pos"][0] - 88.0, o["pos"][1] + 165.0))
            vslot = v["slot"]
            print(f"--- Stage 3: {label} (slot={vslot} def={want_def:#x}) ---", flush=True)

            # 3a. Unoccupied rest state (0.5s)
            rest_samples = sample_for(gdb, hwnd, v["datum_ptr"], 0.5, 0.033, None)
            v_entry: dict[str, Any] = {
                "found": True,
                "slot": vslot,
                "def_idx": f"{want_def:#x}",
                "boarded": False,
                "exited": False,
                "rest": summarize_rest(rest_samples),
            }
            print(f"  REST: {v_entry['rest']}", flush=True)
            result["vehicles"][label] = v_entry
            save_json(args.out, result)

            # Refresh vehicle position
            gdb.pause()
            v_now = get_object_by_slot(gdb, vslot)
            gdb.resume()
            if not v_now:
                result["vehicles"][label] = v_entry
                save_json(args.out, result)
                continue
            vx, vy, vz = v_now["pos"]
            fwx, fwy = v_now["fwd"][0], v_now["fwd"][1]
            fwl = math.hypot(fwx, fwy) or 1.0
            fx, fy = fwx / fwl, fwy / fwl
            lx, ly = -fy, fx
            dx, dy = center_x - vx, center_y - vy
            dl = math.hypot(dx, dy) or 1.0
            ux, uy = dx / dl, dy / dl

            # 4 clean boarding spots: left side, right side, rear, toward map center
            spots = [
                ("left", vx + lx * 1.35, vy + ly * 1.35, vz + 0.45),
                ("right", vx - lx * 1.35, vy - ly * 1.35, vz + 0.45),
                ("rear", vx - fx * 1.50, vy - fy * 1.50, vz + 0.45),
                ("center", vx + ux * 1.50, vy + uy * 1.50, vz + 0.45),
            ]

            # 3b. Direct xy_b Havok-aware teleport beside vehicle + STRICT post-teleport check!
            boarded = False
            for attempt_idx, (sname, tx, ty, tz) in enumerate(spots):
                tp = teleport_biped_havok(gdb, uslot, (tx, ty, tz), wait_s=0.45)
                result["teleport_diags"].append({"vehicle": label, "attempt": attempt_idx, "spot": sname, **tp})
                print(
                    f"  TELEPORT[{sname}] ok={tp['ok']} hits={tp['xy_hits']} n_patched={tp['n_patched']} "
                    f"after={tp.get('after')} dist={tp.get('dist_2d')}",
                    flush=True,
                )
                save_json(args.out, result)
                if not tp["ok"]:
                    print(
                        "ABORT: Havok teleport did NOT stick — refusing to blind-walk! "
                        f"diag={json.dumps(tp)}",
                        flush=True,
                    )
                    result["aborted_reason"] = f"teleport_failed_{label}"
                    save_json(args.out, result)
                    return 3
                # Tap X up to 2x to board
                for _ in range(2):
                    qmp_tap(hwnd, "x", 0.22, 0.45)
                    gdb.pause()
                    p_chk = get_object_by_slot(gdb, uslot)
                    gdb.resume()
                    if p_chk and (p_chk["parent"] & 0xFFFF) == vslot:
                        boarded = True
                        break
                if boarded:
                    break

            v_entry["boarded"] = boarded
            print(f"  BOARDED={boarded}", flush=True)
            if boarded:
                time.sleep(0.45)
                s_straight = sample_for(gdb, hwnd, v["datum_ptr"], 2.5, 0.033, ["e"])
                s_coast = sample_for(gdb, hwnd, v["datum_ptr"], 2.0, 0.033, None)
                s_turn = sample_for(gdb, hwnd, v["datum_ptr"], 1.8, 0.033, ["e", "l"])
                s_boost = sample_for(gdb, hwnd, v["datum_ptr"], 1.5, 0.033, ["e", "w"])
                qmp_tap(hwnd, "x", 0.22, 0.05)
                s_exit = sample_for(gdb, hwnd, v["datum_ptr"], 1.0, 0.033, None)
                gdb.pause()
                p_end = get_object_by_slot(gdb, uslot)
                gdb.resume()
                v_entry["exited"] = bool(not p_end or p_end["parent"] == -1)
                v_entry["straight"] = summarize_straight(s_straight)
                v_entry["coast"] = summarize_coast(s_coast)
                v_entry["turn"] = summarize_turn(s_turn)
                v_entry["boost"] = summarize_straight(s_boost)
                v_entry["post_exit"] = summarize_post_exit(s_exit)
                print(f"  STRAIGHT:  {v_entry['straight']}", flush=True)
                print(f"  COAST:     {v_entry['coast']}", flush=True)
                print(f"  TURN:      {v_entry['turn']}", flush=True)
                print(f"  BOOST:     {v_entry['boost']}", flush=True)
                print(f"  POST_EXIT: {v_entry['post_exit']}", flush=True)

            result["vehicles"][label] = v_entry
            save_json(args.out, result)

        print(f"ALL TRIALS COMPLETE -> {args.out}", flush=True)
        return 0
    finally:
        try:
            release_all_keys(hwnd)
        except Exception:
            pass
        try:
            gdb.resume()
        except Exception:
            pass
        gdb.close()


if __name__ == "__main__":
    raise SystemExit(main())
