#!/usr/bin/env python3
"""Automated multi-client MP & Campaign Co-op loopback stress harness for FaberH2.

Usage examples:
  python engine/port/tools/mp_stress_test.py --mode mp --clients 4 --map lockout
  python engine/port/tools/mp_stress_test.py --mode coop --clients 4 --map 03a_oldmombasa --difficulty 1
  python engine/port/tools/mp_stress_test.py --mode mp --clients 4 --map lockout --mcc-dir "<MCC>/halo2"
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_ENGINE = REPO_ROOT / "engine" / "port" / "build" / "win32-release" / "faberh2_engine.exe"
DEFAULT_GAME_DIR = Path(
    r"C:\Users\LeviB\Projects\FaberSuite\FaberOnline\FaberOnline - Testing\build\windows\Suite\FaberH2\game_data"
)


def parse_cli_summary(stdout: str) -> dict:
    info = {
        "auth": False,
        "sent": 0,
        "recv": 0,
        "rejected": -1,
        "remote_players": 0,
        "server_tick": 0,
        "tu15_join": False,
    }
    for line in stdout.splitlines():
        if "auth=1" in line:
            info["auth"] = True
        if "initiated native TU1.5 session join" in line:
            info["tu15_join"] = True
        m = re.search(
            r"mp_sync\[cli\]: shutdown \(sent=(\d+), recv=(\d+), rejected=(\d+), remote_players=(\d+), server_tick=(\d+)\)",
            line,
        )
        if m:
            info["sent"] = int(m.group(1))
            info["recv"] = int(m.group(2))
            info["rejected"] = int(m.group(3))
            info["remote_players"] = int(m.group(4))
            info["server_tick"] = int(m.group(5))
    return info


def main() -> int:
    ap = argparse.ArgumentParser(description="FaberH2 multi-client MP/Co-op stress test")
    ap.add_argument("--mode", choices=["mp", "coop"], default="mp")
    ap.add_argument("--clients", type=int, default=4)
    ap.add_argument("--map", default="lockout")
    ap.add_argument("--variant", default="slayer")
    ap.add_argument("--difficulty", type=int, default=1)
    ap.add_argument("--port-base", type=int, default=11800)
    ap.add_argument("--host-frames", type=int, default=900)
    ap.add_argument("--client-frames", type=int, default=260)
    ap.add_argument("--engine", default=str(DEFAULT_ENGINE))
    ap.add_argument("--game-dir", default=str(DEFAULT_GAME_DIR))
    ap.add_argument("--mcc-dir", default="")
    args = ap.parse_args()

    eng = Path(args.engine)
    if not eng.exists():
        print(f"ERROR: engine not found: {eng}", file=sys.stderr)
        return 2

    content_flag = "--mcc-dir" if args.mcc_dir else "--game-dir"
    content_dir = args.mcc_dir if args.mcc_dir else args.game_dir
    if not os.path.isdir(content_dir):
        print(f"ERROR: content dir not found: {content_dir}", file=sys.stderr)
        return 2

    n_clients = max(1, min(16 if args.mode == "mp" else 8, args.clients))
    max_players = max(n_clients, 8 if args.mode == "coop" else 16)
    tmp = Path(tempfile.mkdtemp(prefix=f"fh2_stress_{args.mode}_{n_clients}_"))
    host_proc = None
    cli_procs: list[tuple[int, subprocess.Popen]] = []

    try:
        host_cmd = [
            str(eng),
            content_flag, content_dir,
            "--user-dir", str(tmp / "host"),
            "--dedicated",
            "--mode", args.mode,
            "--map", args.map,
            "--max-players", str(max_players),
            "--port", str(args.port_base),
            "--max-frames", str(args.host_frames),
            "--server-name", f"Stress_{args.mode}_{n_clients}",
        ]
        if args.mode == "coop":
            host_cmd += ["--difficulty", str(args.difficulty)]
        else:
            host_cmd += ["--variant", args.variant]

        host_lines: list[str] = []
        ready = threading.Event()
        host_proc = subprocess.Popen(
            host_cmd, cwd=str(REPO_ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
        )

        def read_host() -> None:
            assert host_proc and host_proc.stdout
            for line in host_proc.stdout:
                host_lines.append(line.rstrip())
                if "map loaded summary" in line:
                    ready.set()

        rt = threading.Thread(target=read_host, daemon=True)
        rt.start()
        if not ready.wait(timeout=35.0):
            print("WARNING: host did not log 'map loaded summary' within 35s", file=sys.stderr)
        time.sleep(0.5)

        for i in range(n_clients):
            c_port = args.port_base + 2 + i
            c_cmd = [
                str(eng),
                content_flag, content_dir,
                "--user-dir", str(tmp / f"cli_{i}"),
                "--headless",
                "--port", str(c_port),
                "--connect", f"127.0.0.1:{args.port_base}",
                "--max-frames", str(args.client_frames),
            ]
            p = subprocess.Popen(
                c_cmd, cwd=str(REPO_ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
            )
            cli_procs.append((i, p))
            time.sleep(0.65)

        cli_results = []
        for i, p in cli_procs:
            out, _ = p.communicate(timeout=90)
            info = parse_cli_summary(out)
            info["idx"] = i
            info["rc"] = p.returncode
            info["tail"] = out.splitlines()[-10:]
            cli_results.append(info)

        host_proc.wait(timeout=60)
        rt.join(timeout=2.0)

        srv_auth = sum(1 for l in host_lines if "peer authenticated" in l)
        srv_tu15 = any("native TU1.5 system-link host active" in l for l in host_lines)
        srv_shut = next((l for l in reversed(host_lines) if "mp_sync[srv]: shutdown" in l), "")
        srv_coop = any("configured online Co-op" in l for l in host_lines)
        srv_err = [l for l in host_lines if "ERROR STATE" in l or "FATAL" in l]

        print(f"=== FaberH2 Stress Test: mode={args.mode} map={args.map} clients={n_clients} content={content_flag[2:]} ===")
        print(f"  HOST_RC={host_proc.returncode} srv_auth={srv_auth} srv_tu15={srv_tu15} srv_coop={srv_coop}")
        if srv_shut:
            print(f"  {srv_shut}")
        for e in srv_err[:5]:
            print(f"  HOST_ERR: {e}")

        all_ok = (host_proc.returncode == 0) and (not srv_err)
        for r in cli_results:
            c_ok = (r["rc"] == 0) and (
                (r["auth"] and r["recv"] > 0 and r["rejected"] == 0) or r["tu15_join"]
            )
            all_ok = all_ok and c_ok
            print(
                f"  CLI[{r['idx']}] rc={r['rc']} auth={int(r['auth'])} tu15={int(r['tu15_join'])} "
                f"sent={r['sent']} recv={r['recv']} rej={r['rejected']} rem={r['remote_players']} tick={r['server_tick']}"
            )
            if not c_ok and r.get("tail"):
                for tl in r["tail"]:
                    print(f"    CLI[{r['idx']}]> {tl}")

        print(f"STRESS_RESULT={'PASS' if all_ok else 'FAIL'}")
        return 0 if all_ok else 1
    finally:
        for _, p in cli_procs:
            if p.poll() is None:
                p.kill()
        if host_proc and host_proc.poll() is None:
            host_proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
