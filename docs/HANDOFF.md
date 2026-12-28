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

---

## 4. Next Up: Phase 2 (Start Here After Clear!)

**Goal**: Decompile and implement overworld **combat, all 12 weapons, projectiles, HUD, 6DoF VR hand aiming, and diegetic wrist radar**.

### Concrete Phase 2 Tasks (Reference `build/decomp-c/p/all_functions.c`)
1. **Full 512-byte `SaveState` & Game Progression (`src/game/save_state.{h,cpp}`)**:
   - Port `docs/18-the-save-game.md` / `tools/savegame.py`: D/O/A current & earned (capped 128.0), Agility drain & refill (`GameTick` `0x01c764`), rank ladder & crashed/in-use bitmaps (`AllocRank` `0x00aee4`, `PlayerTier` `0x008dc4`), 64 pickup slots, 12 weapon ammo counts, state word (`+0x8c`), `RithmShapeCache` (`0x009138`).
2. **Combat, Projectiles & All 12 Weapons (`src/game/combat.{h,cpp}`)**:
   - Read decompiled C in `build/decomp-c/p/all_functions.c` for:
     - `FireShot` (`0x0295fc`), `SpawnShot` (`0x0447fc`), projectile array (`0x08a1ec`, 64 × 92-byte slots), projectile update/collision & `DrawTo` beam geometry.
     - All 12 ammo algorithms (`BOOMERANG`, `HEX`, `NUKE`, `STUNYA`, `PUSHYA`, `ICE`, `OFA`, `SWITCHYA`, `ANNABALLS`, `ASHFLAY`, `CHAFF`, `PEMS`) + default shot & `ScrambleMover` (`0x04603c`).
     - `ResolveHit` (`0x00bff0`), `CrashMover` (`0x00b4d8`), `CreditCrash` (`0x00211c`), `Huffman` (`0x00cb58`), `PickUpWeapon` (`0x043d0c`), and `MoverShoot` (`0x006128`) / `CrowdAim` (`0x006ac8`) alarm logic.
   - Render 3D glowing energy bolts/beams/explosions & Huffman static pickups in `VkWorldRenderer`.
3. **6DoF VR Hand Aiming (`src/xr/xr_context.*`)**:
   - Add `/user/hand/right/input/aim/pose` & `/user/hand/left/input/aim/pose` OpenXR pose actions + action spaces, weapon cycle action (`A`/grip), map toggle (`B`/left trigger), pause (`X`/`Menu`).
   - Render a stylized 3D cyber-arm/emitter + aiming laser on the dominant hand and pass its 3D aim ray into `FireShot`.
4. **Native Font Loader, 2D HUD & Diegetic VR Wrist Radar (`src/assets/font_loader.*`, `src/render/vk_hud.*`)**:
   - Port the 10 anti-aliased 3-bit `.font` files (`tools/font.py`, `docs/11-fonts.md`).
   - Render D/O/A bars, rank, weapon slots/ammo, rotating near+far radar (`NearHUD.Maps` + `FarHUD.Maps`), warning banners, and Pause Menu (`DrawPauseRow` `0x024adc`) as a 2D overlay on desktop and as a **diegetic off-hand wrist display** (plus optional floating visor HUD) in VR.
5. **Verification**: Add `tests/phase2_tests.cpp` verifying combat damage, rank promotion, Huffman collection, weapon pickups, and full Linux + Quest 3 APK builds.

### Remaining Roadmap After Phase 2
- **Phase 3**: Shell (`launchme`), Front End (`CinepakSubroutine` menus/stats/interludes/Cinepak VR theater quad via `tdk_stream.c`), DOAsys Spire & Lip-Sync (`SpeechSubroutine`), Native 44.1 kHz Audio Engine (SDL3/Oboe + AIFF + SDX2 + 3 native spire synths + optional 3D HRTF).
- **Phase 4**: All 9 Boss Encounters (`RunEncounter` `0x03c9ac`) + Final Encounter (`p1e`, Perfect One AI & 3 endings).
- **Phase 5**: Steam Frame native Linux ARM64 cross-build (`XR_FB_foveation` + `XR_EXT_eye_gaze_interaction` + Roy controllers), Windows x64 build verification, performance tuning, and packaging.

---

## 5. Quick Build Commands

```sh
# Linux x64 build + unit tests + smoke test
cmake --preset linux-x64 && cmake --build --preset linux-x64
./build/linux-x64/immercenary_tests
./build/linux-x64/immercenary --smoke-load

# Recompile GLSL shaders if edited
python3 scripts/compile_shaders.py

# Quest 3 / Steam Frame Lepton Android ARM64 APK
JAVA_HOME=$HOME/Android/jdk-17 ANDROID_HOME=$HOME/Android/Sdk \
  platforms/android/gradlew -p platforms/android assembleDebug --no-daemon

# Re-run Ghidra 12.2 3DO decompiler (if needed)
./scripts/decompile_3do.sh [launchme|p|p1e|CinepakSubroutine|SpeechSubroutine]
```
