# Immercenary Native Decompilation & VR Port — Session Handoff

**Branch**: `main` in `/mnt/guru/Modern/Immercenary3d/pc-immercenary`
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

- **Repo**: `/mnt/guru/Modern/Immercenary3d/pc-immercenary` (branch `main`)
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

### Phase 4 — COMPLETE
- **Encounter Territory Detection & `NoEncounter*HUD.Maps` / `P1E*HUD.Maps` Switching (`src/assets/radar_maps.{h,cpp}`)**:
  - Loaded `NoEncounterNearHUD.Maps` / `NoEncounterFarHUD.Maps` and `P1ENearHUD.Maps` / `P1EFarHUD.Maps` alongside `NearHUD.Maps` / `FarHUD.Maps`.
  - Ported exact `HUDMapIsEncounter` (`0x01ec44`) per-cell switching across all 8 lieutenant patrol territories (bits 3..10 in `SaveState::flags`: Medusa, Tesla, Balkan, Silva, Fly, Riberto, Chameleon, Chance), verifying real disc transitions (`Medusa 3->1`, `Silva 3->0`) and zero encounter sites in `P1E`.
  - Ported exact `SetHomeBoxes` (`0x0226f0`) + `fn_0223ec` trigger boxes for all 9 lieutenants, including Loki's exact unlock guard `(flags & 0x7f8) == 0`.
- **Second-Family `.B3D` Loader & Boss Wall CEL Banks (`src/assets/b3d_loader.*`, `src/assets/cel_assets.*`)**:
  - Added `WorldB3D::load_encounter_b3d2` (exact `0x031a74` 16×16 lattice `[-128..112]` + streamed file vertices + `'NEWO'` groups) for `MedusaEncounter.B3D` (319 quads), `RibertoEncounter.B3D` (155 quads), and `ChameleonEncounter.B3D` (184 quads), plus `append_arena_perimeter` for Balkan's open court.
  - Added `WorldCelBank::load_chunked_cels` supporting all 8 chunked boss wall CEL banks (including Tesla's stride-3 mip groups) + 3 boss AIFF SFX (`FlyBuzz.aiff`, `MedusaDoorsMoving.aiff`, `SPARK.aiff`).
- **All 9 Lieutenant Boss Encounters (`src/game/encounters.{h,cpp}`, `src/game/combat.cpp`)**:
  - Ported `RunEncounter` (`0x03c9ac`), `LieutenantGone` (`0x03e7b0`), and `CrashMover` (`0x00b518`) overworld refusal (`d = 0x1000` outside encounters).
  - Implemented all 9 encounters with authentic arenas & gimmicks: Medusa (pyramid/frost volleys), Tesla (power plant shield recharge + 3-way spark arc), Balkan (court rush + knockback shockwave + guard), Silva (in-place overworld ambush), Fly (aerial hover `+4.0` + buzz strafe), Riberto (spring leaps + guard), Chameleon (mansion stealth cloak + decloak ambush), Chance (cathedral dice-roll patterns), and Loki (stadium hub with Raven ally; defeating Loki clears bit 11 and auto-launches `p1e`).
- **Final Encounter (`p1e`) — Perfect One AI & All 3 Endings (`src/game/final_encounter.{h,cpp}`)**:
  - Loads `Perfect/P1EncWorld.B3D` (8,463 quads, 0 failures) + `P1ENearHUD.Maps`/`P1EFarHUD.Maps` + `StartPositions.dat`.
  - Ported exact `0x0052a4` stat-to-form selector (`omax -> PerfectMale 16`, `dmax -> PerfectFemale 17`, `amax -> PerfectRobot 18` with exact tie coin flips), `0x01b9d8` 128u approach trigger & relocation (`Female -> (500, 425)`, `Robot -> (500, -600)`), and per-form combat AI (Male crab-rush volleys, Female `0xb4`-tick invulnerable melt puddle, Robot `RandomBits(6)` flip-jump height parabola).
  - On defeat: writes exact `0x0161b4` `SaveState::ending_id` (`0`/`1`/`2`), promotes to Rank 1, and chains `P1MaleDeath.strm` / `P1FemaleDeath.strm` / `P1RobotDeath.strm` → `GameWin.strm` in `CinepakPlayer` VR Theater.
- **Vulkan Arena Hot-Swap & Unified Integration (`src/render/vk_world_renderer.*`, `src/game/overworld_app.*`, `src/xr/xr_context.cpp`)**:
  - Added leak-free `VkWorldRenderer::reload_world_geometry` (reusing descriptor sets across Overworld ↔ Boss Arena ↔ `p1e` swaps) and boss shield/stealth visual rendering.
- **Verified**:
  - `cmake --preset linux-x64 && cmake --build --preset linux-x64` — clean!
  - `./build/linux-x64/immercenary_tests`, `immercenary_phase2_tests`, `immercenary_phase3_tests`, `immercenary_phase4_tests` — **ALL PASSED**!
  - `./build/linux-x64/immercenary --smoke-load` — **Passed**!
  - `platforms/android`: `./gradlew assembleDebug` — **BUILD SUCCESSFUL** (`app-debug.apk`, 1.6 MB).

---

### Phase 5 & Final Polish — COMPLETE (All Phases Done + 120 FPS + Visual Polish + CI!)
- **OpenXR Advanced VR Extensions & Optional 120 FPS Mode (`src/xr/xr_context.{h,cpp}`, `src/render/vk_context.{h,cpp}`, `src/game/shell.h`, `src/render/vk_frontend.cpp`)**:
  - Negotiates optional `XR_FB_foveation` + `XR_FB_foveation_configuration` + `XR_FB_swapchain_update_state` (+ `XR_FB_foveation_vulkan`) and applies `MEDIUM + DYNAMIC` foveation to all Vulkan eye swapchains on Quest 3 & Steam Frame.
  - Negotiates optional `XR_EXT_eye_gaze_interaction` (`/user/eyes_ext/input/gaze_ext/pose` action + space) with live 6DoF gaze ray tracking and gaze-aim fallback when hand controllers aren't active.
  - **Optional 120 FPS High-Refresh Mode**: toggleable via Title Menu (`FPS MODE: 120 HZ` / `90/STD`), `--120hz` CLI flag, or desktop `F12` hotkey; dynamically calls `xrRequestDisplayRefreshRateFB` (120 Hz vs 90 Hz) on Quest 3 / Steam Frame and switches Desktop Vulkan swapchains between `MAILBOX`/`IMMEDIATE` and `FIFO` while keeping the 1995 fixed-60 Hz simulation deterministic with smooth sub-tick visual interpolation.
  - Supports **Valve Steam Frame (Roy)** (`/interaction_profiles/valve/steam_frame_controller`), **Meta Quest 3 Touch**, **Valve Index**, and **Khronos Simple** interaction profiles.
- **Visual & Authenticity Polish (`src/assets/cel_assets.*`, `src/game/encounters.*`, `src/game/combat.cpp`, `src/game/final_encounter.cpp`, `src/render/vk_world_renderer.*`)**:
  - **360° VR Scrolling Cloud Dome**: decodes retail `Perfect/Clouds/LongCloud.cel` and `Perfect/Loki/StadiumCloud.cel` and renders a 24-segment horizon ring drifting smoothly around the sky in both Overworld and Loki's Stadium.
  - **Boss Arena Dedicated Floors & Signature Animated Props**: loads each instanced lieutenant's retail floor texture (`pyrfloorDetail.bcel`, `Tesla/FloorFar.cel`, `BalkanCels.Cels`, `Torus1aNear.bcel`, `Riberto/floorNear.cel`, `Chameleon/FloorNear.cel`, `ChmainNear.bcel`, `AllFloorPatterns.1`) and animated arena props (`waterfall.anim`, `plasma.anim`, `torch4.anim`, `gears.anim`, `fireplace.anim`, `potflame.anim`, `flag.anim`), hot-swapped cleanly into `VkWorldRenderer`.
  - **Expressive Character Combat Animations**: decodes & packs 35 secondary retail combat animations (`stand`, `hit`, `strike`/`punch`/`stk`, `defend`, `Stealth`, `pmale.crab`, `pfemale.melt`, `probot.flip`) with live state selection (`special -> hit -> strike -> stand -> run`).
- **Vulkan Performance & Lifecycle Hardening (`src/render/vk_context.*`, `src/render/vk_world_renderer.*`)**:
  - Cached XR eye `VkFramebuffer`s per `(VkImageView, VkExtent2D)` eliminating per-frame framebuffer creation/destruction churn on mobile Quest 3 / Steam Frame GPUs.
  - Added desktop 0×0 minimize guarding, automatic `VK_ERROR_OUT_OF_DATE_KHR`/`VK_SUBOPTIMAL_KHR` swapchain recovery, null-map/bounds checks on dynamic vertex/index uploads, and descriptor-set binding guard when `wall_index_count_ == 0`.
- **Cross-Platform Toolchains, GitHub Actions CI & Packaging (`CMakeLists.txt`, `CMakePresets.json`, `cmake/toolchains/`, `.github/workflows/build.yml`, `scripts/package_release.sh`, `README.md`)**:
  - Audited entire `src/` tree: zero POSIX-only APIs, full `NOMINMAX`/`WIN32_LEAN_AND_MEAN`/`/utf-8` Windows support, `-Wall -Wextra` warning-clean build.
  - Added GitHub Actions CI (`.github/workflows/build.yml`) building Linux x64 Release, Windows x64 MSVC Release, and Android ARM64 OpenXR APK on every push/PR to `main`.
  - Updated root `README.md` with full ImmercenaryVR documentation, build/deploy instructions, controls, and upstream attribution.
  - Added presets & toolchains for `linux-x64`, `linux-x64-release`, `linux-x64-asan` (ASan + UBSan + LSan), `linux-arm64-steamframe`, `windows-x64`, and `windows-x64-mingw`.
  - Added `scripts/package_release.sh` producing clean `build/dist/` packages (Linux x64 Release + Quest 3 / Steam Frame Lepton ARM64 APK, zero copyrighted disc assets).
- **Deep Codebase Robustness & Bug-Proofing Audit (`src/**`, `tests/phase5_tests.cpp`)**:
  - Hardened every binary parser against integer overflow, NaN/Inf, out-of-bounds reads, and OOM allocations (`font_loader.cpp`, `cinepak_player.cpp`, `audio_engine.cpp`, `b3d_loader.cpp`, `doasys.cpp`), added atomic `.tmp`→rename saves (`shell.cpp`), and NaN/Inf hardware input sanitization (`world_sim.cpp`).
  - Added `tests/phase5_tests.cpp`: fuzzing all parsers, NaN/Inf injection, atomic save recovery, 1,800-tick combat/12-weapon/audio-mixer stress test, rapid Overworld ↔ All 9 Boss Arenas (floors & props) ↔ `p1e` cycling, 120 FPS toggle, 360° clouds, and expressive character combat animations.
- **OpenXR Haptics, VR Comfort, Persistent Settings & Missing-Disc UX (`src/core/settings.{h,cpp}`, `src/xr/xr_context.*`, `src/render/vk_hud.*`, `src/render/vk_frontend.*`)**:
  - OpenXR controller haptics (`xrApplyHapticFeedback`) on both hands for weapon recoil, incoming damage, Nuke AoE, Huffman/weapon pickups, and Balkan shockwaves.
  - Persistent `settings.ini` (atomic `.tmp`→rename) + in-game `SETTINGS / VR...` menu (`ShellMode::SettingsMenu`): Language, 120 FPS Mode, Smooth Turn vs 15°/30°/45° Snap Turn, Left-Handed Mode (swaps aim hand, trigger, cyber-arm, and mirrored diegetic wrist HUD), peripheral Motion Comfort Vignette, Haptics toggle, Seated Height Offset, Master Volume, and Authentic 1995 Momentum.
  - Top-center Boss / Perfect One Health & Status Bar (`SHLD`/`CLK`) on HUD & VR wrist display, peripheral radial crimson hit-flash & low-Defense heartbeat pulse (`VkHud::record_draw_eye_effects`), dynamic retail `Intro.music` + `BadSpire` audio during Boss/Final Encounters, and a zero-asset built-in 5×7 font Missing-Disc VR/Desktop setup panel with automatic 2-second disc hot-reload.
  - Added 4th GitHub Actions CI job (`linux-arm64-steamframe` on `ubuntu-24.04-arm`) plus tag-triggered (`v*`) GitHub Release packaging across all 4 platforms.
- **Custom Android / Quest 3 Adaptive Launcher Icon (`platforms/android/app/src/main/res/`, `AndroidManifest.xml`)**:
  - Original obsidian & titanium VR visor + glowing cyan/amber spire emblem across all densities (`mdpi`..`xxxhdpi`, round icons, and `432x432` adaptive foreground with `#080C17` background; explicitly un-ignored in `.gitignore`).
- **Verified**:
  - `-Wall -Wextra`: **0 compiler warnings** across all native sources!
  - **AddressSanitizer + UndefinedBehaviorSanitizer + LeakSanitizer (`linux-x64-asan`)**: ALL 5 test suites (`phase1`..`phase5`) + `--smoke-load --120hz` — **0 errors, 0 UB, 0 leaks**!
  - `./scripts/package_release.sh`: Linux x64 Release + Android ARM64 APK (`immercenary-vr-arm64.apk`, v1.0.0) — **BUILD SUCCESSFUL**!
  - **GitHub Actions CI (`.github/workflows/build.yml`)**: All 4 platforms green (`Linux x64`, `Linux ARM64 Steam Frame`, `Windows x64 MSVC`, `Android ARM64 APK`).

### Phase 6 — Japanese (`日本語`) Localization, 3D Binaural Audio & VR/Visual Enhancement Pack — COMPLETE
- **Full Japanese (`日本語`) Localization & UTF-8 Glyph Renderer (`src/core/localization.*`, `src/assets/font_loader.cpp`, `scripts/gen_jp_glyphs.py`, `src/assets/jp_glyphs.h`)**:
  - 3-way language selection (`Original` / `English` / `日本語`) covering Title/Settings/Boss Rush/Pause/Stats/HUD/Weapons/Characters/Boss Subtitles/Combat Banners/DOAsys subjects.
  - Embedded 395-glyph 3-bit anti-aliased Japanese bitmap table (21 KB, generated from Noto Sans CJK JP via `scripts/gen_jp_glyphs.py`) with UTF-8 decoding in `ImmerFont`.
- **Dynamic Real-Time Lighting, Shadows, Sky, Water & Retro 3DO Shaders (`shaders/world.{vert,frag}`, `src/render/shaders_spv.h`, `src/render/vk_world_renderer.*`)**:
  - 16-light dynamic `LightingUbo` (projectiles, explosions, muzzle flash, flickering `pr.bright` potflames/torches, arena props, boss auras, Huffman drops), VR Wrist/Weapon Flashlight spotlight cone, wall ground-contact AO, 24 soft circular contact blob shadows, animated lake water specular shimmer & fresnel, cyberpunk gradient sky dome + **Dynamic Day/Night / Neon Weather Cycle** (`Auto Cycle` / `Cyber-Midnight` / `Neon Dusk` / `Electric Dawn`), 3 Visual Style presets (`Enhanced` / `Classic 1995` / `3DO Retro` 4×4 Bayer RGB555 dither), and instantaneous Linear/Nearest texture filtering toggle.
- **3D Stereo Weather, Ripples, Smart VR Weapon Polish, Weapon Wheel & 3D Holotable (`src/render/vk_world_renderer.*`, `src/xr/xr_context.*`)**:
  - 3D stereo cyber-rain/arena embers/data-motes, detonation spark bursts, expanding 3D lake-wading ripple rings, animated cyber-arm recoil + glowing emitter coils + low-ammo pulsing, and Smart VR Laser Lock-On (wall/floor/enemy raycast + rotating 3D holographic target diamond + floating enemy health bar).
  - **Physical VR Radial Weapon Wheel** (hold off-hand trigger + push turn stick + release to equip any of 8 weapons) and **Interactive 3D Minimap / Tactical Holotable** floating above the off-hand wrist when Map is toggled.
- **True 3D Binaural Spatial Audio + Acoustic Arena Reverb + Procedural World Audio (`src/audio/audio_engine.*`)**:
  - Live 6DoF HMD head-tracking listener pose (`set_listener_pose`), Woodworth ITD micro-delay, per-ear head-shadowing ILD low-pass filter, front/back pinna darkening, elevation cues, stereo early-reflection + reverb tank (open city vs. echoing boss arenas), spatialized wall impacts / Huffmans / DOAsys Spire hum, plus synthesized pavement footsteps, lake wading splashes, and cyberpunk city wind/power-grid ambience.
- **Boss Rush, Boss Intro Title Card, Roomscale Dodge, Damage Popups/Arcs, Cyber-Cheats & Performance HUD (`src/game/combat.*`, `src/game/world_sim.*`, `src/game/overworld_app.*`, `src/render/vk_hud.*`, `src/core/settings.*`)**:
  - `BossRushMenu` (jump directly into any of the 9 Lieutenant Arenas or any of the 3 Perfect One forms).
  - Polished 3.6s glassmorphic **Boss Intro Title Card** (localized name + subtitle, neon corner brackets, animated sweep bar, 3D floating VR visor).
  - Physical **6DoF Roomscale Ducking (`< 1.15m`) & Leaning Dodge**, 3D neon floating damage numbers & golden Rank-Up popups, 3D positional damage indicator arcs, Desktop micro screen-shake + VR haptic curves, practice **God Mode / Infinite Ammo** toggles, and live **Performance HUD** (`FPS / ms / active lights / style / 3D audio`) persisted across 22 rows in `settings.ini`.
- **Verified**:
  - All 5 test suites (`immercenary_tests`..`immercenary_phase5_tests`) + **ASan/UBSan** (`build/linux-x64-asan/immercenary_phase5_tests`) — **0 errors, 0 UB, 0 leaks**!
  - `./scripts/package_release.sh`: Linux x64 Release (748 KB) + Quest 3 / Steam Frame ARM64 APK (`immercenary-vr-arm64.apk`, 2.0 MB) — **BUILD SUCCESSFUL**!

---

## 4. Current Status & Next Steps (Live Quest 3 Playtesting)

All 6 phases are **COMPLETE, verified, committed, and pushed to `origin/main`** (`https://github.com/ramboCoder965/ImmercenaryVR.git`; `upstream` is `https://github.com/vs-sr-dev/pc-immercenary`).
- **Quest 3 (`2G97C5ZH3G00S2`)**: Ready for fresh APK deploy (`build/dist/android-quest3-steamframe/immercenary-vr-arm64.apk`, 2.0 MB) once user gives clearance to test on the headset (retail Europe disc image already on device at `/sdcard/Android/data/org.immercenary.vr/files/immercenary.bin`).
- **Steam Frame native Linux ARM64 & Windows x64 binaries**: Built automatically by GitHub Actions CI on every push to `main` (and attached automatically to GitHub Releases on `v*` tags).

---

## 5. Quick Build Commands

```sh
# Linux x64 build + all 5 unit/fuzz/stress test suites + smoke test
cmake --preset linux-x64 && cmake --build --preset linux-x64
./build/linux-x64/immercenary_tests
./build/linux-x64/immercenary_phase2_tests
./build/linux-x64/immercenary_phase3_tests
./build/linux-x64/immercenary_phase4_tests
./build/linux-x64/immercenary_phase5_tests
./build/linux-x64/immercenary --smoke-load

# Full AddressSanitizer + UBSan + LeakSanitizer verification
cmake --preset linux-x64-asan && cmake --build --preset linux-x64-asan
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ASAN_OPTIONS=detect_leaks=1 ./build/linux-x64-asan/immercenary_phase5_tests

# Package clean Linux x64 Release + Quest 3 / Steam Frame Lepton ARM64 APK
./scripts/package_release.sh

# Recompile GLSL shaders if edited
python3 scripts/compile_shaders.py

# Re-run Ghidra 12.2 3DO decompiler (if needed)
./scripts/decompile_3do.sh [launchme|p|p1e|CinepakSubroutine|SpeechSubroutine]
```
