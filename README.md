# FaberH2 (HALO 2)

Native **Halo 2** port & Suite launcher for **FaberOnline Suite** (`Suite\FaberH2\FaberH2.exe`, `v0.2.3`).

Based on **OpenCommunityEdition/OpenH2** (**GNU AGPL v3.0** — upstream license preserved at `engine/UPSTREAM_OPENH2_LICENSE` and README at `engine/UPSTREAM_OPENH2_README.md`).

- **Branch:** `testing`
- **Master Server `game_id`:** `2`
- **Architecture:** `i686-pc-windows-msvc` (x86)
- **Engine Binary:** `faberh2_engine.exe` (engine `v0.37.4`, built from `engine/port/` via `engine/port/build_windows_x86.ps1 -Config Release`; includes double-precision camera-relative view-projection fix eliminating opening cutscene geometry twitching)
- **Xbox Disc Dir:** `GAME MAPS\halo2_xbox\` (`default.xbe` + `maps\`)
- **Steam MCC Subpath:** `<MCC>\halo2\h2_maps_win64_dx11`
- **Modes:**
  - `FaberH2` (default): Modern PC (`--fps 60 --interp`)
  - `Xbox Version` (`--xbox-authentic` or `HALO_XBOX_MODE=1`): Authentic 2004 Xbox defaults (`--fps 30 --no-interp`, stock FOV)

## Build

```powershell
# 1. Native engine (MSVC x86 + CMake + Ninja)
powershell -ExecutionPolicy Bypass -File engine\port\build_windows_x86.ps1 -Config Release

# 2. Suite launcher wrapper (LLVM Clang x86)
$env:PATH = "C:\Program Files\LLVM\bin;$env:PATH"
python build.py
python build.py --zip   # Also package dist/FaberH2-v0.2.3-windows-x86.zip + dist/SHA256SUMS.txt
```

## Launch Gate

Requires launching from `FaberOnline.exe` (`HALO_EXTERNAL_LAUNCHPAD=1` + live `HALO_FABERLIVE_OVERLAY_PID`). Standalone execution exits with code `78` and redirects to `FaberOnline.exe --launch faberh2`.
