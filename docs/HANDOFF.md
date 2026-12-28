# Immercenary Native Decompilation & VR Port — Session Handoff

**Branch**: `vr-decomp` in `/mnt/guru/Modern/Immercenary3d/pc-immercenary`
**Goal**: 100% native C++20 full decompilation of *Immercenary* (3DO, 1995) with true 6DoF Vulkan 1.1 + OpenXR VR for **Meta Quest 3** and **Valve Steam Frame** (native SteamOS 3 Linux ARM64 + Android 11 Lepton APK compatibility), plus **Windows** and **Linux** flatscreen + PCVR ports.

---

## 1. User Preferences & Ground Rules

- **Full native C++20 decompilation** (NOT static ARM60 recompilation / Portfolio OS emulation in shipping builds).
- **Role of `3dokit/`**:
  - Keep `3dokit` as a submodule.
  - Ship ONLY its clean, zero-dependency C99 disc/media readers (`tdk_opera.c`, `tdk_cel.c`, `tdk_stream.c`) as `tdk_media` (replace only if we build something better).
  - Use `3dokit`'s Python/ARM60/recomp tools strictly as a **dev-time disassembly & verification oracle**.
- **No copyrighted game assets or console BIOS files in git** (all kept under gitignored `build/` or external `Original Media/` / `BIOS/`).
- **Do not modify files outside `/mnt/guru/Modern/Immercenary3d`**.
- **Optional Japanese-to-English language selection**: Keep UI/dialogue strings routed through `Localization` (`src/core/localization.{h,cpp}`) so any Japanese disc text can be translated to English via an optional language setting.
- **Leave Quest 3 headset testing for later** unless the user asks (build & verify APK via Gradle; `adb` saw Quest 3 `2G97C5ZH3G00S2` earlier).

---

## 2. Local Workspace & Tooling Paths

- **Repo**: `/mnt/guru/Modern/Immercenary3d/pc-immercenary` (branch `vr-decomp`)
- **Retail Disc Image**: `/mnt/guru/Modern/Immercenary3d/Original Media/Immercenary (Europe).zip`
  - Unpacked (gitignored): `build/disc-eu-img/Immercenary (Europe).bin` + `.cue`
  - Extracted tree (gitignored): `build/disc-eu/` (symlinked at `extracted`)
  - **Verified 100% identical to USA disc** on all symbol/logic checks (`armmath`, `savegame`, `behave` 156/156, `twin` 938/1066, `speech` 34/34).
- **Console BIOSes (dev oracle only, NOT needed by shipping app)**: `/mnt/guru/Modern/Immercenary3d/BIOS/` (`panafz1.bin`, `panafz10.bin`, `panafz10e-anvil.bin`, etc.)
- **Python venv with `capstone`**: `.venv/bin/python`
- **Ghidra 12.2 Headless 3DO Decomp Pipeline**:
  - Source Ghidra (read-only): `/mnt/guru/Modern/FEDA/.tooling/ghidra/ghidra_12.2_PUBLIC` + JDK 25 `/mnt/guru/Modern/FEDA/.tooling/jdk25/jdk-25.0.5.1+2`
  - Workspace-local executable overlay: `build/ghidra/` (managed automatically by `scripts/decompile_3do.sh`)
  - **All 5 retail executables already batch-decompiled into C pseudocode (0 failures)** in `build/decomp-c/`:
    - `build/decomp-c/p/all_functions.c` (1,243 functions, 75,365 lines — named with `tools/p.sym`, 65 globals, and `3dokit.portfolio` SDK folio wrappers!)
    - `build/decomp-c/p1e/all_functions.c` (1,008 functions, 53,531 lines)
    - `build/decomp-c/CinepakSubroutine/all_functions.c` (461 functions, 19,829 lines)
    - `build/decomp-c/SpeechSubroutine/all_functions.c` (172 functions, 7,965 lines)
    - `build/decomp-c/launchme/all_functions.c` (77 functions, 2,697 lines)
- **Android / Quest 3 Toolchain**:
  - `JAVA_HOME=$HOME/Android/jdk-17`
  - `ANDROID_HOME=$HOME/Android/Sdk` (NDK `29.0.14206865`, `build-tools/36.0.0`, `platforms/android-34` & `android-36`)
  - `glslc`: `$HOME/Android/Sdk/ndk/29.0.14206865/shader-tools/linux-x86_64/glslc`
  - Khronos OpenXR Android Loader: `org.khronos.openxr:openxr_loader_for_android:1.1.67` via Gradle Prefab (`minSdk 30` — works on BOTH Meta Quest 3 AND Valve Steam Frame Lepton!).
- **Linux System Libraries**: `clang++` 21, `cmake` 4.2.3, `ninja`, `sdl3` (`/usr/local`), `vulkan` 1.4.341; OpenXR SDK `1.1.45` and GLM `1.0.1` fetched via CMake `FetchContent`.

---

## 3. Completed Phases (Status)

### Phase 0 — COMPLETE
- Europe disc audited & verified against all `tools/*.py --verify` scripts.
- Ghidra 12.2 + `3dokit` headless decompiler (`tools/ghidra/export_3do_meta.py`, `tools/ghidra/Decompile3do.java`, `scripts/decompile_3do.sh`) ran across all 5 executables (**2,961/2,961 functions, 0 failed**).
- Unified CMake (`CMakeLists.txt`, `CMakePresets.json`), Android Gradle project (`platforms/android/`), and `scripts/deploy_quest3.sh` created.

### Phase 1 — COMPLETE
- **Direct-from-disc native C++20 asset loaders (`src/assets/`)**:
  - `opera_vfs.{h,cpp}`: unified case-insensitive VFS over `.bin`/`.img`/`.iso`/`.cue` (`tdk_opera`) or directory + 3DO `$Alias/` expansion.
  - `b3d_loader.{h,cpp}`: `WorldB3D` (2,680 records, 8,463 quads, 373 props, 1,174 items + deterministic `Rand3DO` procedural trees) and `MoversB3D` (19 classes).
  - `cel_assets.{h,cpp}`: `WorldCelBank` (`PerfectWorld.CELS` 3,603 slots, prefers 4x mip), `FloorAssets` (`AllFloor` + `AllLakePals` 4 animated lake frames + 256×256 tile map), `OverworldSprites` (28 static objects, 26 prop anims, 19 character anims).
  - `radar_maps.{h,cpp}`: `NearHUD.Maps` + `FarHUD.Maps` + exact `MapProbe` (`0x011094`/`0x011180`) and `LineBlocked` (`0x04439c`).
- **Native overworld simulation (`src/game/`)**:
  - `world_sim.{h,cpp}` & `overworld_app.{h,cpp}`: fixed 59.94 Hz sim + high-refresh interpolation, `MapProbe` sliding collision, lake wading eye height (`6.0` ↔ `2.0`), 6-tick lake animation, DOA field, 4 wandering crowds, 46 living movers, Direct VR Locomotion + Authentic 3DO Momentum toggle.
- **Vulkan 1.1 3D Renderer (`src/render/`, `shaders/`)**:
  - `world.vert` / `world.frag` compiled via `scripts/compile_shaders.py` → embedded `src/render/shaders_spv.h`.
  - `texture_atlas.{h,cpp}`: height-sorted shelf packing fits **876/876 wall textures** + 19 floor tiles in one 4096×4096 atlas and **1,222/1,222 sprite frames** in one 4096×4096 sprite atlas.
  - `vk_context.{h,cpp}` (color + depth for desktop & XR eyes) + `vk_world_renderer.{h,cpp}` (3 draw calls/eye: static city walls, dynamic 35×35 animated floor patch, upright cylindrical billboards with turntable view mirroring + lake crop + distance fog).
- **OpenXR 6DoF Stereo & Actions (`src/xr/`, `src/platform/`)**:
  - `xr_context.{h,cpp}`: asymmetric `XrFovf` Vulkan projection, 6DoF HMD pose (`1 world unit = 0.28 m`), OpenXR action sets (`move`, 30° snap `turn`, `sprint`, `fire`) for Quest 3 Touch + Valve Index/Steam Frame.
  - `main_desktop.cpp` (WASD + mouselook + gamepad + `--vr` + `--smoke-load`) and `main_android.cpp` (Quest 3 / Steam Frame Lepton).
- **Verified**:
  - `cmake --preset linux-x64 && cmake --build --preset linux-x64` — clean!
  - `./build/linux-x64/immercenary_tests` — **ALL PHASE 1 CHECKS PASSED**!
  - `./build/linux-x64/immercenary --smoke-load` — **Passed**!
  - `platforms/android`: `./gradlew assembleDebug` — **BUILD SUCCESSFUL** (`app-debug.apk`, 1.4 MB).

### Phase 2 — COMPLETE
- **Full 512-byte `SaveState` & Game Progression (`src/game/save_state.{h,cpp}`)**:
  - Bit-exact big-endian 512-byte serialization matching `docs/18-the-save-game.md` (`+0x00`..`+0x1ff`), `NewGame` (`0x01c5b0`), `EnterPerfect` (`0x01c45c`), `GameTick` (`0x01c764` Agility drain/refill), 5-tier rank bitmaps (`AllocRank` `0x00aee4`, `MarkRankInUse` `0x00b278`, `ClearRankInUse` `0x00b3a8`), `PlayerTier` (`0x008dc4`), `RithmShapeCache` (`0x009138`), 64 pickup slots, 12 ammo counts, exact 16×3 Huffman reward table (`0x00ce94`), and shell end-of-jump folding (`fold_end_of_jump`).
- **Overworld Combat, 64-Slot Projectiles & All 12 Weapons (`src/game/combat.{h,cpp}`)**:
  - Ported `FireShot` (`0x0295fc`), `fn_029574`, `SpawnShot` (`0x0447fc`), `ResolveHit` (`0x00bff0`), `CrashMover` (`0x00b4d8`), `CreditCrash` (`0x00211c`), `Huffman` (`0x00cb58`), `PickUpWeapon` (`0x043d0c`), `ScrambleMover` (`0x04603c`), and `MoverShoot` / `CrowdAim` (`0x006128`, `0x006ac8`).
  - All 12 ammo algorithms + standard laser implemented: `BOOMERANG`, `HEX`, `NUKE`, `STUNYA`, `PUSHYA`, `ICE`, `OFA`, `SWITCHYA`, `ANNABALLS`, `ASHFLAY`, `CHAFF`, `PEMS`.
  - Alpha-blended 3D FX pass (`shaders/fx.{vert,frag}`) in `VkWorldRenderer`: volumetric energy bolts/beams, expanding AoE explosions, rotating Huffman static drops, and world weapon pickup beacons.
- **6DoF VR Hand Aiming & Diegetic Cyber-Arm (`src/xr/xr_context.*`, `src/render/vk_world_renderer.*`)**:
  - Added `/user/hand/right/input/aim/pose` & `/user/hand/left/input/aim/pose` OpenXR pose actions & spaces, weapon cycle (`A`), map toggle (`B`), pause (`Menu`), stylized 3D cyber-arm/emitter + aiming laser on the dominant hand feeding its 3D aim ray into `FireShot`.
- **Native 3DO Font Loader, 2D HUD & Diegetic VR Wrist Radar (`src/assets/font_loader.*`, `src/render/vk_hud.*`, `shaders/hud.{vert,frag}`)**:
  - Full C++20 decoder for all 10 retail 3-bit anti-aliased `.font` files (851/851 glyphs verified exact byte-for-byte) + decoded `AllWeaponIcons` CEL art.
  - D/O/A bars, rank/tier, 3 weapon slots with icons/ammo, rotating `NearHUD.Maps` + `FarHUD.Maps` radar with live mover/Huffman/pickup blips, warning/info banners, and 4-row Pause Menu (`DrawPauseRow` `0x024adc`) rendered as a 2D overlay on desktop and as a **diegetic 3D off-hand wrist display** (+ floating pause visor) in VR.
- **Verified**:
  - `cmake --preset linux-x64 && cmake --build --preset linux-x64` — clean!
  - `./build/linux-x64/immercenary_tests` — **ALL PHASE 1 CHECKS PASSED**!
  - `./build/linux-x64/immercenary_phase2_tests` — **ALL PHASE 2 CHECKS PASSED**!
  - `./build/linux-x64/immercenary --smoke-load` — **Passed**!
  - `platforms/android`: `./gradlew assembleDebug` — **BUILD SUCCESSFUL** (`app-debug.apk`, 1.5 MB).

### Phase 3 — COMPLETE
- **Optional Localization & Shell State Machine (`src/core/localization.{h,cpp}`, `src/game/shell.{h,cpp}`)**:
  - `Localization` registry with `Original` / `English` language toggle exposed on the main menu (ready for optional Japanese-to-English translation).
  - Native `GameShell` porting `launchme` jump bookkeeping (`begin_jump` / `end_jump`), 40-entry film table, exact 18-arm + random-pool Interlude Chooser (`0x12a0`), Effectiveness formula (`0x1c20`), and 8-slot save/load browser (`Immerce  %d (%d)`).
- **Native 44.1 kHz Audio Engine (`src/audio/audio_engine.{h,cpp}`)**:
  - Native FORM AIFF/AIFC (8-bit, 16-bit BE PCM, SDX2 via `tdk_sdx2`) decoder loading all 20 overworld SFX clips + streaming `Menu.music`/`Intro.music`, 3D spatialized SFX with VR ITD cues, synchronized film/speech PCM FIFO, and 3 procedural Spire Synths (`GoodSpire`, `BadSpire`, `HealingSpire`), backed by SDL3 AudioStream on Linux/Windows and low-latency AAudio on Android/Quest 3.
- **Cinepak DataStream Player & VR Theater (`src/media/cinepak_player.{h,cpp}`, `src/render/vk_frontend.{h,cpp}`)**:
  - Powered by `3dokit`'s `tdk_stream.c` with Immercenary's exact 3DO ordered RGB555 dither table (plus clean truecolor option), `DACQ`/`MTBL` marker seeking for `*Files` containers & `SpeechStream`, and floating 2.4 m × 1.8 m 6DoF VR Theater Screen / 4:3 desktop presentation.
- **DOAsys Spire & Lip-Sync Engine (`src/game/doasys.{h,cpp}`)**:
  - Parses all 323 letter-to-sound rules, 44-entry mouth table, and 22×50 DOA answer table straight from `Perfect/DOASys/SpeechSubroutine` via `OperaVfs`, plus all 7 `All<Name>Marks` files (331 lines, 3,794 timed words) and `All<Name>Speech.aanim` face animations.
  - Implements `LoadDOAsys` (`0x00d754`), Raven interlude-35 override (`interludes[35] == 1 -> cid 15`), Medusa mask-out (`id 6`), `+0.25` D/O/A spire healing, real-time phoneme lip-sync + `SpeechStream` 22 kHz SDX2 audio, and boss `*Files` video playback.
- **Front-End UI Screens (`src/render/vk_frontend.*`)**:
  - Renders `TitleScreen.3cel` + Main Menu, 8-slot Save/Load browser, Stats Pages 1 & 2 (`StatsPage1.cel`, `StatsPage2.cel`, `AllWeaponIcons`, `AllBWWeaponIcons`, `LostWeapon.cel`), Cinepak Theater, and DOAsys Talking-Head console.
- **Verified**:
  - `cmake --preset linux-x64 && cmake --build --preset linux-x64` — clean!
  - `./build/linux-x64/immercenary_tests` — **ALL PHASE 1 CHECKS PASSED**!
  - `./build/linux-x64/immercenary_phase2_tests` — **ALL PHASE 2 CHECKS PASSED**!
  - `./build/linux-x64/immercenary_phase3_tests` — **ALL PHASE 3 CHECKS PASSED**!
  - `./build/linux-x64/immercenary --smoke-load` — **Passed**!
  - `platforms/android`: `./gradlew assembleDebug` — **BUILD SUCCESSFUL** (`app-debug.apk`, 1.6 MB).

---

## 4. Next Up: Phase 4 (Start Here After Clear!)

**Goal**: All 9 Boss Encounters (`RunEncounter` `0x03c9ac` in `p`) + Final Encounter (`p1e`, Perfect One AI & 3 endings).

### Concrete Phase 4 Tasks (Reference `build/decomp-c/p/all_functions.c`, `build/decomp-c/p1e/all_functions.c`, `docs/20-p1e-the-final-encounter.md`, `docs/13-hud-maps.md`)
1. **Encounter Territory Detection & `NoEncounter*HUD.Maps` Switching (`src/assets/radar_maps.*`)**:
   - Port `0x01ec44` territory lookup: load `NoEncounterNearHUD.Maps` / `NoEncounterFarHUD.Maps` alongside `NearHUD.Maps` / `FarHUD.Maps`, and pick per-cell tiles based on lieutenant alive bits 3..10 in `SaveState::flags` (Medusa, Tesla, Balkan, Silva, Fly, Riberto, Chameleon, Chance) so cleared territories lose their encounter sites (`3 -> 1`, Silva `3 -> 0`)!
   - Trigger boss encounters when walking onto a `PR_ENCOUNTER` (`3`) tile inside an active lieutenant's patrol territory (or entering Loki's arena / Silva's overworld ambush).
2. **All 9 Lieutenant Boss Encounters (`src/game/encounters.{h,cpp}`)**:
   - Load each lieutenant's arena `.B3D` + `.CELS` (`Perfect/Medusa/*`, `Tesla/*`, `Balkan/*`, `Fly/*`, `Riberto/*`, `Chameleon/*`, `Chance/*`, `Loki/*`) + Silva's overworld encounter (`cid 9`).
   - Decompile & port `RunEncounter` (`0x03c9ac`) and each boss's combat/gimmick behavior from `build/decomp-c/p/all_functions.c` (e.g. Medusa doors/ice trail, Tesla sparks/power plant, Balkan bounce/shield, Silva overworld chase, Fly aerial offset +4.0, Riberto, Chameleon stealth, Chance, Loki).
   - On lieutenant defeat: clear bit `cid - 3` in `SaveState::flags`, award boss rank & Huffman static, play victory feedback, and return to overworld with territory cleared!
3. **Final Encounter (`p1e`) — Perfect One AI & 3 Endings (`src/game/final_encounter.{h,cpp}`)**:
   - Reference `docs/20-p1e-the-final-encounter.md` and `build/decomp-c/p1e/all_functions.c`.
   - Load `P1E` world/arena geometry + `P1ENearHUD.Maps` / `P1EFarHUD.Maps`.
   - Implement Perfect One AI (forms: `PerfectMale` 16 -> ending 0, `PerfectFemale` 17 -> ending 1, `PerfectRobot` 18 -> ending 2), Raven/final phase mechanics, and victory trigger setting `SaveState::set_ending_id(0|1|2)` -> playing `P1MaleDeath.strm` / `P1FemaleDeath.strm` / `P1RobotDeath.strm` + `GameWin.strm` in `CinepakPlayer` VR Theater!
4. **Renderer & Shell Integration**:
   - Support hot-swapping active arena `WorldB3D` + `WorldCelBank` into `VkWorldRenderer` when transitioning Overworld ↔ Boss Encounter ↔ Final Encounter (`p1e`) without leaking Vulkan resources.
5. **Verification**: Add `tests/phase4_tests.cpp` verifying all 9 lieutenant encounter arenas & flags clearing, `NoEncounter` map switching, `p1e` Perfect One defeat & all 3 endings, plus full Linux + Quest 3 APK builds.

### Remaining Roadmap After Phase 4
- **Phase 5**: Steam Frame native Linux ARM64 cross-build (`XR_FB_foveation` + `XR_EXT_eye_gaze_interaction` + Roy controllers), Windows x64 build verification, performance tuning, and packaging.

---

## 5. Quick Build Commands

```sh
# Linux x64 build + all unit tests + smoke test
cmake --preset linux-x64 && cmake --build --preset linux-x64
./build/linux-x64/immercenary_tests
./build/linux-x64/immercenary_phase2_tests
./build/linux-x64/immercenary_phase3_tests
./build/linux-x64/immercenary --smoke-load

# Recompile GLSL shaders if edited
python3 scripts/compile_shaders.py

# Quest 3 / Steam Frame Lepton Android ARM64 APK
JAVA_HOME=$HOME/Android/jdk-17 ANDROID_HOME=$HOME/Android/Sdk \
  platforms/android/gradlew -p platforms/android assembleDebug --no-daemon

# Re-run Ghidra 12.2 3DO decompiler (if needed)
./scripts/decompile_3do.sh [launchme|p|p1e|CinepakSubroutine|SpeechSubroutine]
```
