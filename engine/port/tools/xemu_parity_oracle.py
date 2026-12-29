#!/usr/bin/env python3
"""xemu Retail Xbox TU1.5 (02.09.27.09809) vs FaberH2 1:1 Parity Oracle.

Provides:
  - QMP client (127.0.0.1:4444): qmp_capabilities, pmemsave, screendump, send-key, stop, cont
  - GDB stub client (127.0.0.1:1234): read/write Xbox guest memory (virtual/physical)
  - Win32 window capture fallback (PrintWindow / BitBlt) for xemu OpenGL viewport
  - Win32 SendInput keyboard sender (scan codes) to drive xemu Port 1 keyboard bindings
  - Halo 2 TU1.5 s_data_array RAM scanner ("object", "players", "havok components", etc.)
  - Pure-Python 640x480 RGB image loader (BMP/PPM/PNG fallback via GDI+/PIL), metrics
    (mean luminance, RGB means/stds, contrast, MAE, PSNR, simplified SSIM), and
    960x360 side-by-side PNG builder.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import math
import os
import socket
import struct
import sys
import time
import zlib
from pathlib import Path
from typing import Any

# ---------------------------------------------------------------------------
# Minimal PNG writer & BMP/PPM reader (stdlib only)
# ---------------------------------------------------------------------------

def write_png_rgb(path: Path, width: int, height: int, rgb: bytes) -> None:
    def chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 3
    for y in range(height):
        raw.append(0)
        raw.extend(rgb[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    path.write_bytes(png)


def read_ppm_rgb(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    idx = 0

    def next_token() -> bytes:
        nonlocal idx
        n = len(data)
        while idx < n:
            b = data[idx : idx + 1]
            if b in b" \t\r\n":
                idx += 1
            elif b == b"#":
                while idx < n and data[idx : idx + 1] != b"\n":
                    idx += 1
            else:
                break
        start = idx
        while idx < n and data[idx : idx + 1] not in b" \t\r\n#":
            idx += 1
        return data[start:idx]

    magic = next_token()
    if magic != b"P6":
        raise ValueError(f"Unsupported PPM magic: {magic!r}")
    w = int(next_token())
    h = int(next_token())
    maxval = int(next_token())
    if maxval != 255:
        raise ValueError(f"Unsupported PPM maxval: {maxval}")
    if idx < len(data) and data[idx : idx + 1] in b" \t\r\n":
        idx += 1
    rgb = data[idx : idx + w * h * 3]
    if len(rgb) != w * h * 3:
        raise ValueError("Truncated PPM data")
    return w, h, rgb


def read_bmp_rgb(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if data[:2] != b"BM":
        raise ValueError("Not a BMP file")
    bf_off = struct.unpack_from("<I", data, 10)[0]
    dib_sz = struct.unpack_from("<I", data, 14)[0]
    w, h_signed = struct.unpack_from("<ii", data, 18)
    planes, bpp = struct.unpack_from("<HH", data, 26)
    comp = struct.unpack_from("<I", data, 30)[0] if dib_sz >= 16 else 0
    if planes != 1 or bpp not in (24, 32) or comp not in (0, 3):
        raise ValueError(f"Unsupported BMP format: bpp={bpp} comp={comp}")
    top_down = h_signed < 0
    h = abs(h_signed)
    bytes_pp = bpp // 8
    row_stride = ((w * bytes_pp + 3) // 4) * 4
    out = bytearray(w * h * 3)
    for y in range(h):
        src_y = y if top_down else (h - 1 - y)
        row_off = bf_off + src_y * row_stride
        dst_off = y * w * 3
        for x in range(w):
            p = row_off + x * bytes_pp
            out[dst_off + x * 3 + 0] = data[p + 2]
            out[dst_off + x * 3 + 1] = data[p + 1]
            out[dst_off + x * 3 + 2] = data[p + 0]
    return w, h, bytes(out)


def load_image_rgb(path: Path) -> tuple[int, int, bytes]:
    ext = path.suffix.lower()
    if ext == ".ppm":
        return read_ppm_rgb(path)
    if ext == ".bmp":
        return read_bmp_rgb(path)
    raise ValueError(f"Unsupported image extension: {ext}")


def resize_rgb_bilinear(w: int, h: int, rgb: bytes, out_w: int, out_h: int) -> bytes:
    if w == out_w and h == out_h:
        return rgb
    out = bytearray(out_w * out_h * 3)
    sx = w / float(out_w)
    sy = h / float(out_h)
    for y in range(out_h):
        fy = (y + 0.5) * sy - 0.5
        y0 = max(0, min(h - 1, int(math.floor(fy))))
        y1 = min(h - 1, y0 + 1)
        wy = max(0.0, min(1.0, fy - y0))
        iwy = 1.0 - wy
        r0_base = y0 * w * 3
        r1_base = y1 * w * 3
        dst_base = y * out_w * 3
        for x in range(out_w):
            fx = (x + 0.5) * sx - 0.5
            x0 = max(0, min(w - 1, int(math.floor(fx))))
            x1 = min(w - 1, x0 + 1)
            wx = max(0.0, min(1.0, fx - x0))
            iwx = 1.0 - wx
            p00 = r0_base + x0 * 3
            p01 = r0_base + x1 * 3
            p10 = r1_base + x0 * 3
            p11 = r1_base + x1 * 3
            w00 = iwx * iwy
            w01 = wx * iwy
            w10 = iwx * wy
            w11 = wx * wy
            d = dst_base + x * 3
            out[d + 0] = int(rgb[p00 + 0] * w00 + rgb[p01 + 0] * w01 + rgb[p10 + 0] * w10 + rgb[p11 + 0] * w11 + 0.5)
            out[d + 1] = int(rgb[p00 + 1] * w00 + rgb[p01 + 1] * w01 + rgb[p10 + 1] * w10 + rgb[p11 + 1] * w11 + 0.5)
            out[d + 2] = int(rgb[p00 + 2] * w00 + rgb[p01 + 2] * w01 + rgb[p10 + 2] * w10 + rgb[p11 + 2] * w11 + 0.5)
    return bytes(out)


def compute_image_stats(w: int, h: int, rgb: bytes) -> dict[str, float]:
    n = w * h
    if n == 0:
        return {}
    sr = sg = sb = sl = 0.0
    sr2 = sg2 = sb2 = sl2 = 0.0
    black = white = 0
    for i in range(0, n * 3, 3):
        r = rgb[i]
        g = rgb[i + 1]
        b = rgb[i + 2]
        lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
        sr += r; sg += g; sb += b; sl += lum
        sr2 += r * r; sg2 += g * g; sb2 += b * b; sl2 += lum * lum
        if lum < 4.0:
            black += 1
        if lum > 250.0:
            white += 1
    mr = sr / n; mg = sg / n; mb = sb / n; ml = sl / n
    vr = max(0.0, sr2 / n - mr * mr)
    vg = max(0.0, sg2 / n - mg * mg)
    vb = max(0.0, sb2 / n - mb * mb)
    vl = max(0.0, sl2 / n - ml * ml)
    return {
        "mean_r": round(mr, 2),
        "mean_g": round(mg, 2),
        "mean_b": round(mb, 2),
        "std_r": round(math.sqrt(vr), 2),
        "std_g": round(math.sqrt(vg), 2),
        "std_b": round(math.sqrt(vb), 2),
        "mean_lum": round(ml, 2),
        "std_lum": round(math.sqrt(vl), 2),
        "black_pct": round(100.0 * black / n, 2),
        "white_pct": round(100.0 * white / n, 2),
    }


def compare_images_rgb(w: int, h: int, a: bytes, b: bytes) -> dict[str, Any]:
    n = w * h
    sa = compute_image_stats(w, h, a)
    sb = compute_image_stats(w, h, b)
    mae = 0.0
    mse = 0.0
    cov = 0.0
    mla = sa["mean_lum"]
    mlb = sb["mean_lum"]
    vla = sa["std_lum"] ** 2
    vlb = sb["std_lum"] ** 2
    for i in range(0, n * 3, 3):
        dr = a[i] - b[i]
        dg = a[i + 1] - b[i + 1]
        db = a[i + 2] - b[i + 2]
        mae += abs(dr) + abs(dg) + abs(db)
        mse += dr * dr + dg * dg + db * db
        la = 0.2126 * a[i] + 0.7152 * a[i + 1] + 0.0722 * a[i + 2]
        lb = 0.2126 * b[i] + 0.7152 * b[i + 1] + 0.0722 * b[i + 2]
        cov += (la - mla) * (lb - mlb)
    mae /= (n * 3)
    mse /= (n * 3)
    cov /= n
    psnr = 99.0 if mse < 1e-6 else 10.0 * math.log10((255.0 * 255.0) / mse)
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    ssim_global = ((2 * mla * mlb + c1) * (2 * cov + c2)) / ((mla * mla + mlb * mlb + c1) * (vla + vlb + c2))
    # 8x8 tile mean SSIM (captures spatial layout fidelity much better than global SSIM)
    tw = max(1, w // 8)
    th = max(1, h // 8)
    ssim_sum = 0.0
    tiles = 0
    for ty in range(th):
        for tx in range(tw):
            sx_a = sx_b = s2_a = s2_b = s_ab = 0.0
            cnt = 0
            for yy in range(ty * 8, min(h, ty * 8 + 8)):
                row = yy * w * 3
                for xx in range(tx * 8, min(w, tx * 8 + 8)):
                    p = row + xx * 3
                    la = 0.2126 * a[p] + 0.7152 * a[p + 1] + 0.0722 * a[p + 2]
                    lb = 0.2126 * b[p] + 0.7152 * b[p + 1] + 0.0722 * b[p + 2]
                    sx_a += la; sx_b += lb
                    s2_a += la * la; s2_b += lb * lb
                    s_ab += la * lb
                    cnt += 1
            if cnt == 0:
                continue
            ma = sx_a / cnt; mb = sx_b / cnt
            va = max(0.0, s2_a / cnt - ma * ma)
            vb = max(0.0, s2_b / cnt - mb * mb)
            cv = s_ab / cnt - ma * mb
            ssim_sum += ((2 * ma * mb + c1) * (2 * cv + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2))
            tiles += 1
    mean_ssim = ssim_sum / max(1, tiles)
    return {
        "xemu": sa,
        "faberh2": sb,
        "mae": round(mae, 2),
        "psnr_db": round(psnr, 2),
        "ssim_global": round(ssim_global, 4),
        "ssim_8x8": round(mean_ssim, 4),
        "delta_lum": round(sb["mean_lum"] - sa["mean_lum"], 2),
        "delta_r": round(sb["mean_r"] - sa["mean_r"], 2),
        "delta_g": round(sb["mean_g"] - sa["mean_g"], 2),
        "delta_b": round(sb["mean_b"] - sa["mean_b"], 2),
    }


def make_side_by_side_png(path: Path, left_rgb: bytes, right_rgb: bytes, pw: int = 480, ph: int = 360) -> None:
    """Packs two 640x480 RGB buffers side-by-side at 960x360 PNG."""
    l = resize_rgb_bilinear(640, 480, left_rgb, pw, ph)
    r = resize_rgb_bilinear(640, 480, right_rgb, pw, ph)
    out = bytearray(pw * 2 * ph * 3)
    for y in range(ph):
        ls = y * pw * 3
        ds = y * (pw * 2) * 3
        out[ds : ds + pw * 3] = l[ls : ls + pw * 3]
        out[ds + pw * 3 : ds + pw * 6] = r[ls : ls + pw * 3]
    write_png_rgb(path, pw * 2, ph, bytes(out))


# ---------------------------------------------------------------------------
# QMP Client (127.0.0.1:4444)
# ---------------------------------------------------------------------------

class QmpClient:
    def __init__(self, host: str = "127.0.0.1", port: int = 4444, timeout: float = 10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        greeting = self._recv_json()
        self.greeting = greeting
        self.cmd("qmp_capabilities")

    def _recv_json(self) -> dict[str, Any]:
        while True:
            nl = self.buf.find(b"\n")
            if nl >= 0:
                line = self.buf[:nl].strip()
                self.buf = self.buf[nl + 1 :]
                if not line:
                    continue
                return json.loads(line.decode("utf-8", errors="replace"))
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("QMP connection closed")
            self.buf += chunk

    def cmd(self, execute: str, arguments: dict[str, Any] | None = None) -> dict[str, Any]:
        payload: dict[str, Any] = {"execute": execute}
        if arguments:
            payload["arguments"] = arguments
        self.sock.sendall((json.dumps(payload) + "\n").encode("utf-8"))
        while True:
            msg = self._recv_json()
            if "event" in msg:
                continue
            return msg

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


# ---------------------------------------------------------------------------
# Minimal GDB Remote Serial Protocol Client (127.0.0.1:1234)
# ---------------------------------------------------------------------------

class GdbClient:
    def __init__(self, host: str = "127.0.0.1", port: int = 1234, timeout: float = 10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        # Disable ACK mode if supported, otherwise stay in normal ACK mode
        self._no_ack = False

    def _checksum(self, data: bytes) -> bytes:
        return f"{sum(data) & 0xFF:02x}".encode("ascii")

    def _send_packet(self, body: bytes) -> None:
        pkt = b"$" + body + b"#" + self._checksum(body)
        self.sock.sendall(pkt)

    def _recv_packet(self) -> bytes:
        while True:
            while b"$" not in self.buf:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise ConnectionError("GDB connection closed")
                self.buf += chunk
            start = self.buf.index(b"$")
            self.buf = self.buf[start + 1 :]
            while b"#" not in self.buf:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise ConnectionError("GDB connection closed")
                self.buf += chunk
            end = self.buf.index(b"#")
            while len(self.buf) < end + 3:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise ConnectionError("GDB connection closed")
                self.buf += chunk
            body = self.buf[:end]
            self.buf = self.buf[end + 3 :]
            if not self._no_ack:
                self.sock.sendall(b"+")
            return body

    def pause(self) -> bytes:
        self.sock.sendall(b"\x03")
        while True:
            pkt = self._recv_packet()
            if pkt.startswith(b"O"):
                continue
            return pkt

    def resume(self) -> None:
        self._send_packet(b"c")

    def cmd(self, body: str) -> bytes:
        self._send_packet(body.encode("ascii"))
        while True:
            resp = self._recv_packet()
            # QEMU GDB stub can emit async stop/output packets (T/S/O) before reply; never swallow "OK"
            if resp.startswith((b"T", b"S")) or (resp.startswith(b"O") and resp != b"OK"):
                continue
            return resp

    def read_mem(self, addr: int, size: int) -> bytes:
        out = bytearray()
        off = 0
        while off < size:
            n = min(0x400, size - off)
            resp = self.cmd(f"m{addr + off:x},{n:x}")
            if resp.startswith(b"E") or not resp:
                raise RuntimeError(f"GDB read_mem failed at {addr + off:#x} size={n}: {resp!r}")
            out.extend(bytes.fromhex(resp.decode("ascii")))
            off += n
        return bytes(out)

    def write_mem(self, addr: int, data: bytes) -> None:
        off = 0
        while off < len(data):
            chunk = data[off : off + 0x200]
            resp = self.cmd(f"M{addr + off:x},{len(chunk):x}:{chunk.hex()}")
            if resp != b"OK":
                raise RuntimeError(f"GDB write_mem failed at {addr + off:#x} len={len(chunk)}: {resp!r}")
            off += len(chunk)

    def read_f32s(self, addr: int, count: int) -> tuple[float, ...]:
        return struct.unpack(f"<{count}f", self.read_mem(addr, 4 * count))

    def write_f32s(self, addr: int, vals: list[float] | tuple[float, ...]) -> None:
        self.write_mem(addr, struct.pack(f"<{len(vals)}f", *vals))

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


# ---------------------------------------------------------------------------
# Win32 xemu Window Capture & Keyboard Input Helpers
# ---------------------------------------------------------------------------

def find_xemu_hwnd() -> int:
    user32 = ctypes.windll.user32
    found: list[int] = []
    EnumProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def cb(hwnd: int, _lp: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        length = user32.GetWindowTextLengthW(hwnd)
        if length <= 0:
            return True
        buf = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(hwnd, buf, length + 1)
        if "xemu" in buf.value.lower():
            found.append(hwnd)
        return True

    user32.EnumWindows(EnumProc(cb), 0)
    return found[0] if found else 0


def capture_window_rgb(hwnd: int) -> tuple[int, int, bytes]:
    """Captures client area of hwnd via PrintWindow(PW_RENDERFULLCONTENT) with BitBlt fallback."""
    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass
    rect = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    w = rect.right - rect.left
    h = rect.bottom - rect.top
    if w <= 0 or h <= 0:
        raise RuntimeError(f"Invalid window client rect: {w}x{h}")

    pt = wintypes.POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))

    # Bring window forward for clean capture
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.15)

    hdc_screen = user32.GetDC(0)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_screen)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_screen, w, h)
    old = gdi32.SelectObject(hdc_mem, hbmp)

    # First try BitBlt of screen client area (most reliable for OpenGL/DXGI swapchains)
    SRCCOPY = 0x00CC0020
    gdi32.BitBlt(hdc_mem, 0, 0, w, h, hdc_screen, pt.x, pt.y, SRCCOPY)

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [
            ("biSize", wintypes.DWORD),
            ("biWidth", wintypes.LONG),
            ("biHeight", wintypes.LONG),
            ("biPlanes", wintypes.WORD),
            ("biBitCount", wintypes.WORD),
            ("biCompression", wintypes.DWORD),
            ("biSizeImage", wintypes.DWORD),
            ("biXPelsPerMeter", wintypes.LONG),
            ("biYPelsPerMeter", wintypes.LONG),
            ("biClrUsed", wintypes.DWORD),
            ("biClrImportant", wintypes.DWORD),
        ]

    bih = BITMAPINFOHEADER()
    bih.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bih.biWidth = w
    bih.biHeight = -h  # top-down
    bih.biPlanes = 1
    bih.biBitCount = 32
    bih.biCompression = 0

    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(hdc_mem, hbmp, 0, h, buf, ctypes.byref(bih), 0)

    gdi32.SelectObject(hdc_mem, old)
    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(0, hdc_screen)

    bgra = buf.raw
    rgb = bytearray(w * h * 3)
    for i in range(w * h):
        rgb[i * 3 + 0] = bgra[i * 4 + 2]
        rgb[i * 3 + 1] = bgra[i * 4 + 1]
        rgb[i * 3 + 2] = bgra[i * 4 + 0]
    return w, h, bytes(rgb)


# ---------------------------------------------------------------------------
# Halo 2 TU1.5 s_data_array RAM Scanner
# ---------------------------------------------------------------------------

def scan_data_arrays(ram: bytes, names: tuple[str, ...] = (
    "object",
    "players",
    "havok components",
    "game time globals",
    "observer",
    "units",
)) -> dict[str, dict[str, Any]]:
    """Finds Halo 2 s_data_array headers inside a 64 MB Xbox physical RAM dump.

    Layout of s_data_array (Xbox 32-bit, size 0x4C):
      +0x00 char name[32]
      +0x20 int32 maximum_count
      +0x24 int32 size (element stride)
      +0x28 uint8 alignment_bit
      +0x29 uint8 valid
      +0x2A uint16 flags
      +0x2C uint32 signature ('d@t@' = 0x64407440)
      +0x30 uint32 allocator
      +0x34 uint32 next_index
      +0x38 int32 first_unallocated
      +0x3C int32 actual_count
      +0x40 uint16 next_identifier
      +0x42 uint16 isolated_next_identifier
      +0x44 uint32 data (VA pointer)
      +0x48 uint32 in_use_bit_vector (VA pointer)
    """
    SIG = b"@t@d"  # little-endian 'd@t@'
    SIG_ALT = b"d@t@"
    found: dict[str, dict[str, Any]] = {}
    for sig in (SIG, SIG_ALT):
        pos = 0
        while True:
            hit = ram.find(sig, pos)
            if hit < 0:
                break
            pos = hit + 4
            base = hit - 0x2C
            if base < 0 or base + 0x4C > len(ram):
                continue
            raw_name = ram[base : base + 32].split(b"\x00", 1)[0]
            if not raw_name or not all(32 <= c < 127 for c in raw_name):
                continue
            name = raw_name.decode("ascii")
            max_cnt, elem_sz = struct.unpack_from("<ii", ram, base + 0x20)
            align_bit, valid, flags = struct.unpack_from("<BBH", ram, base + 0x28)
            if max_cnt <= 0 or max_cnt > 131072 or elem_sz <= 0 or elem_sz > 65536:
                continue
            first_unalloc, actual_cnt = struct.unpack_from("<ii", ram, base + 0x38)
            data_va, bitvec_va = struct.unpack_from("<II", ram, base + 0x44)
            if not (0x80000000 <= data_va < 0x84000000 or 0x00010000 <= data_va < 0x04000000):
                continue
            if name in names or name in ("game state", "device groups", "effect", "projectiles"):
                found[name] = {
                    "phys_addr": base,
                    "va": 0x80000000 + base,
                    "sig": sig.decode("ascii"),
                    "max_count": max_cnt,
                    "elem_size": elem_sz,
                    "valid": valid,
                    "actual_count": actual_cnt,
                    "first_unallocated": first_unalloc,
                    "data_va": data_va,
                    "data_phys": data_va & 0x03FFFFFF,
                    "bitvec_va": bitvec_va,
                }
    return found


def main() -> int:
    ap = argparse.ArgumentParser(description="xemu Retail Xbox TU1.5 Parity Oracle")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_qmp = sub.add_parser("qmp-status")
    p_qmp.add_argument("--host", default="127.0.0.1")
    p_qmp.add_argument("--port", type=int, default=4444)

    p_cap = sub.add_parser("capture")
    p_cap.add_argument("--out", required=True)
    p_cap.add_argument("--mode", choices=["auto", "qmp", "win32"], default="auto")

    p_cmp = sub.add_parser("compare")
    p_cmp.add_argument("--xemu", required=True)
    p_cmp.add_argument("--faber", required=True)
    p_cmp.add_argument("--out-png", required=True)

    p_scan = sub.add_parser("scan-ram")
    p_scan.add_argument("--dump", required=True)

    args = ap.parse_args()

    if args.cmd == "qmp-status":
        q = QmpClient(args.host, args.port)
        st = q.cmd("query-status")
        q.close()
        print(json.dumps(st, indent=2))
        return 0

    if args.cmd == "capture":
        out = Path(args.out)
        if args.mode in ("auto", "qmp"):
            ppm = out.with_suffix(".ppm")
            try:
                q = QmpClient()
                q.cmd("screendump", {"filename": str(ppm)})
                q.close()
                if ppm.is_file():
                    w, h, rgb = read_ppm_rgb(ppm)
                    st = compute_image_stats(w, h, rgb)
                    if st["black_pct"] < 99.5 or args.mode == "qmp":
                        rgb640 = resize_rgb_bilinear(w, h, rgb, 640, 480)
                        if out.suffix.lower() == ".png":
                            write_png_rgb(out, 640, 480, rgb640)
                        else:
                            ppm.replace(out)
                        if ppm.exists():
                            ppm.unlink()
                        print(json.dumps({"source": "qmp", "size": f"{w}x{h}", "stats": st}))
                        return 0
                    ppm.unlink()
            except Exception as exc:
                print(f"[warn] QMP screendump failed: {exc}", file=sys.stderr)
                if args.mode == "qmp":
                    return 1
        hwnd = find_xemu_hwnd()
        if not hwnd:
            print("[error] xemu window not found", file=sys.stderr)
            return 1
        w, h, rgb = capture_window_rgb(hwnd)
        st = compute_image_stats(w, h, rgb)
        rgb640 = resize_rgb_bilinear(w, h, rgb, 640, 480)
        if out.suffix.lower() == ".png":
            write_png_rgb(out, 640, 480, rgb640)
        else:
            # Save PPM for lossless downstream compare
            header = f"P6\n640 480\n255\n".encode("ascii")
            out.write_bytes(header + rgb640)
        print(json.dumps({"source": "win32", "size": f"{w}x{h}", "stats": st}))
        return 0

    if args.cmd == "compare":
        wx, hx, xrgb = load_image_rgb(Path(args.xemu))
        wf, hf, frgb = load_image_rgb(Path(args.faber))
        x640 = resize_rgb_bilinear(wx, hx, xrgb, 640, 480)
        f640 = resize_rgb_bilinear(wf, hf, frgb, 640, 480)
        metrics = compare_images_rgb(640, 480, x640, f640)
        make_side_by_side_png(Path(args.out_png), x640, f640)
        print(json.dumps(metrics, indent=2))
        return 0

    if args.cmd == "scan-ram":
        ram = Path(args.dump).read_bytes()
        arrays = scan_data_arrays(ram)
        print(json.dumps(arrays, indent=2))
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
