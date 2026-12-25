# FaberH2 (HALO 2)

Sister repository for **HALO 2** inside **FaberOnline Suite** (`Suite\FaberH2\FaberH2.exe`).

- **Branch:** `testing`
- **Master Server `game_id`:** `2`
- **Architecture:** `i686-pc-windows-msvc`
- **Xbox / 360 Disc Dir:** `GAME MAPS\halo2_xbox\` (`default.xbe` + `maps\`)
- **Steam MCC Subpath:** `<MCC>\halo2\h2_maps_win64_dx11`
- **Upstream Target:** OpenCommunityEdition/OpenH2 (AGPL-3.0) or kirklandsig/halo2-decompiled (GPL-3.0)
- **Planned Scope:** Target: 1080p/4K widescreen Vulkan, 60+ FPS, multi-game master server (game_id=2), CGNAT FaberTunnel

## Build

```powershell
$env:PATH = "C:\Program Files\LLVM\bin;$env:PATH"
python build.py
```

## Launch Gate

Requires launching from `FaberOnline.exe` (`HALO_EXTERNAL_LAUNCHPAD=1` + live `HALO_FABERLIVE_OVERLAY_PID`). Standalone execution exits with code `78` and redirects to `FaberOnline.exe --launch faberh2`.
