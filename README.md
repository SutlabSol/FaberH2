# FaberH2 (HALO 2)

Native **Halo 2** port & Suite launcher for **FaberOnline Suite** (`Suite\FaberH2\FaberH2.exe`, `v0.13.0`).

## Upstream & Credits

- **Fork base:** **[OpenCommunityEdition/halo2](https://github.com/OpenCommunityEdition/halo2)** (`TU1.5`, `halo07`, and `1.3248.0.0` MCC v13 reference decompilation by `@killzone64`, `@cybersecurity`, and `@bnunu`, **GNU AGPL v3.0** — upstream license preserved at `engine/UPSTREAM_HALO2_LICENSE` and decompilation README at `engine/UPSTREAM_HALO2_README.md`). Our native Windows/Vulkan renderer, shader & lighting pipeline, Havok/MOPP physics runtime, MCC v13 content loader, stock `h2gr` BlamLive PGCR & `/t/halo2` live client, RCE/memory-safety hardening, and FaberOnline Suite integration are built directly on top of this decompilation.
- **Cherry-picked references:** Targeted credit to **[OpenCommunityEdition/OpenH2](https://github.com/OpenCommunityEdition/OpenH2)** for select community parity ideas/checks (custom profile save/load exact-size verification patterns, Phase 1 security criteria, and TU 1.5 Pass 2 hardening bug classes `#60–#81`).

- **Branch:** `testing`
- **Master Server `game_id`:** `2`
- **Architecture:** `i686-pc-windows-msvc` (x86)
- **Engine Binary:** `faberh2_engine.exe` (engine `v0.48.0`, built from `engine/port/` on full `02.09.27.09809_TU1.5` source via `engine/port/build_windows_x86.ps1 -Config Release`; includes MCC v13 `1.3248.0.0`-audited uncompressed map/shared-map/extra-tag/LOD0+LOD2/strict-WDP loader hardening, shortest-path quaternion frame interpolation with `900.0` WU² threshold, per-node cuts, object/light/lens-flare interpolation & invalidation hooks, RCE/memory-safety security hardening across networking, path sandboxing, ASLR/DEP/CFG, CNG HMAC-SHA256 save signatures, zlib 1.3.2 upgrade, retired 1992 libtiff, custom profile save/load hardening & exact-size signature verification, defaults to native-DPI borderless fullscreen with live `Alt+Enter` / F10 toggle, auto mouse capture in gameplay, automatic Xbox/MCC font cache validation & self-healing, plasma bolt light-volume/contrail & decal VB lifetime fixes, breakable surface visibility, widescreen weather plate projection & camera-relative snow parallax, authentic-scale full-alpha snow droplets, object/vehicle lens flare occlusion, calibrated fusion coil / `plasma_one_channel_illum` & `two_add_env_illum` glow intensity, 3-channel self-illumination / meter / glass / Energy Sword `plasma_mask_offset` shaders, glass/water/overshield/radar fixes, keyframed machine & gravity lift phantom physics, hanging constraint anchoring, debris friction, 14-point OBB vehicle hull collision & child-turret self-hit ignore, full Warthog suspension travel & COM-centered rotation, unoccupied hover/antigrav vehicle leveling & clean sleep, flipped Ghost anti-tunneling, double-precision camera-relative view-projection fix, native TU1.5 v1.1 retail MP balance/netpoint/stability patches, and selective `halo07` text chat, custom map discovery, and `halostats.cc` 1,000G telemetry)
- **Xbox Disc Dir:** `GAME MAPS\halo2_xbox\` (`default.xbe` + `maps\`)
- **Steam MCC Subpath:** `<MCC>\halo2\h2_maps_win64_dx11`
- **Modes:**
  - `FaberH2` (default): Modern PC (`--fps 60 --interp --tu15-balance`)
  - `Xbox Version` (`--xbox-authentic` or `HALO_XBOX_MODE=1`): Authentic 2004 Xbox defaults (`--fps 30 --no-interp --no-tu15-balance`, stock FOV)

## Build

```powershell
# 1. Native engine (MSVC x86 + CMake + Ninja)
powershell -ExecutionPolicy Bypass -File engine\port\build_windows_x86.ps1 -Config Release

# 2. Suite launcher wrapper (LLVM Clang x86)
$env:PATH = "C:\Program Files\LLVM\bin;$env:PATH"
python build.py
python build.py --zip   # Also package dist/FaberH2-v0.6.1-windows-x86.zip + dist/SHA256SUMS.txt
```

## Launch Gate

Requires launching from `FaberOnline.exe` (`HALO_EXTERNAL_LAUNCHPAD=1` + live `HALO_FABERLIVE_OVERLAY_PID`). Standalone execution exits with code `78` and redirects to `FaberOnline.exe --launch faberh2`.
