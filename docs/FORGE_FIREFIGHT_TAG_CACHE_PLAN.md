# Halo 2 Forge & Firefight — Donor Tag-Cache Architecture Plan

**Status:** Design Plan Only (No Forge/Firefight editing UI implemented yet)  
**Target Engine:** `FaberH2` (`engine/port/src/platform/cache_files_native.cpp`, `engine/port/src/content/mcc_content.cpp`)

---

## 1. Goals & Constraints
- **Zero retail `.map` mutation:** Never modify Xbox `.map` files, XISOs, or Steam MCC `.map` files on disk.
- **Dual-source parity:** Work identically over both Xbox v8 caches and MCC v13 caches (`k_oh2_map_source_standard` / `k_oh2_map_source_mcc`).
- **Deterministic multiplayer sync:** Host and clients validate Forge variant and Firefight wave manifests by SHA-256 hash.

---

## 2. Runtime Donor Tag-Cache Injection Layer
Layered directly above `cache_files_native.cpp`:

1. **Tag Arena Expansion:**
   - Reserve a virtual tag arena appended after the loaded map's `tag_data_size` (matching the existing MCC `arena_alloc()` pattern).
   - Expand the runtime `tag_instances` table capacity by `+2048` synthetic tag slots so injected donor tags receive real `datum_index` handles usable everywhere in Halo 2's engine (`object_new`, `unit_new`, `scenery`, `vehicle`, `ai_place`).
2. **Cross-Map Donor Reader (`donor_tag_cache.cpp`):**
   - Opens any installed Halo 2 campaign or multiplayer `.map` (Xbox or MCC) in read-only mode.
   - Walks the transitive dependency graph of a requested root tag (e.g., `bipd`, `vehi`, `weap`, `char`, `scen`, `bloc`, `eqip`), remapping internal tag references, `string_id`s (via `xbox_tu15_string_ids.h`), and raw resource offsets (geometry `blkh`, bitmap `textures.dat` / raw pixels, sound chunks) into the host map's virtual offset space.
   - Deduplicates tags already present in the host map by `(group_tag, normalized_tag_path)`.
3. **Loose-Tag Override Hook:**
   - Optional `%LOCALAPPDATA%\FaberH2\tags\` overlay directory for custom-authored community assets (future phase), resolved before donor `.map` fallback.

---

## 3. Forge (`.h2forge`) Variant Schema
Lightweight binary/JSON variant file saved per map under `saves/forge/<map_stem>/<variant>.h2forge`:
- **Header:** Magic `H2FR`, version `1`, base `map_stem`, `map_checksum`, budget limit & used cost, author metadata.
- **Palette Entries:** List of donor tags to inject at map load (`group_tag`, `tag_path`, `donor_map`, `max_instances`, `cost`).
  - Core Monitor biped injected from `03a_oldmombasa.map` / `06a_sentinelwalls.map` (`objects\characters\monitor\monitor`) with flight physics + grab/spawn beam hook.
- **Placed Objects:** Array of `{ palette_id, position[3], forward[3], up[3], team_index, respawn_ticks, flags, spawn_order }`.
- **Network Sync:** Host transmits `.h2forge` payload in compressed chunks during pre-game lobby load before simulation tick 0.

---

## 4. Firefight Donor AI & Wave Spawner Plan
- **Donor Campaign AI Packs:** Pull `char` (AI character), `styl` (combat style), `bipd`, `weap`, `proj`, `jmad`, and `snd!` dialogue trees from installed Halo 2 campaign maps (`01b_spacestation`, `03a_oldmombasa`, `04b_floodlab`, `06b_floodzone`, `07a_highcharity`).
- **Wave Definition JSON (`saves/firefight/<preset>.json`):**
  - Sets / Rounds / Waves with skull flags, reinforcement squad templates, spawn zone tags, drop-pod / Phantom entry triggers, and escalating difficulty multipliers.
- **Runtime Bridge:** Hooked into `ai/squads.cpp` and `game/game_engine.cpp` using the host's authoritative tick loop (`30 Hz`), with clients receiving standard Halo 2 replicated unit/effect updates.

---

## 5. Phased Rollout
1. **Phase 1:** Read-only donor tag dependency walker + arena injection unit tests (`faberh2_tests.exe`).
2. **Phase 2:** Forge Monitor biped injection + `.h2forge` object placement & persistence (offline first).
3. **Phase 3:** Lobby variant sync for multiplayer Forge sessions.
4. **Phase 4:** Firefight campaign AI donor pack loader + wave director.
