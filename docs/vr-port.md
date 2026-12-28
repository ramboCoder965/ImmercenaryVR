# Immercenary Native Decompilation & VR Port

This branch (`vr-decomp`) implements a **100% native C++20 decompilation** of *Immercenary* (3DO, 1995) with true 6DoF Vulkan + OpenXR VR support and native desktop builds — without shipping ARM60 CPU emulation or Portfolio OS emulation.

## Supported Targets

- **Meta Quest 3** (Standalone Android `arm64-v8a`, `minSdk 30`, standard Khronos OpenXR + Vulkan 1.1)
- **Valve Steam Frame**
  - **Primary**: Native SteamOS 3 Linux `aarch64` (`linux-arm64-steamframe` preset)
  - **Secondary**: Standard Android 11 (`minSdk 30`) APK via Valve **Lepton** (same APK as Quest 3, zero mandatory Meta-only SDK calls)
  - **Streamed**: Windows / Linux PCVR via Steam Link / OpenXR
- **Linux (`x86_64`)**: Desktop flatscreen (SDL3 + Vulkan) and PCVR (OpenXR)
- **Windows (`x86_64`)**: Desktop flatscreen (SDL3 + Vulkan) and PCVR (OpenXR)

## Role of `3dokit/`

- **Shipped runtime (`tdk_media`)**: Only the clean, zero-dependency C99 disc & media readers (`3dokit/runtime/tdk_opera.c`, `tdk_cel.c`, `tdk_stream.c`) are linked into the game binary to read retail `.bin`/`.img`/`.iso`/`.cue` disc images, CELs, and Cinepak/SDX2 DataStreams directly.
- **Dev-only oracle**: `3dokit/arm*`, `3dokit/recomp`, and `3dokit/runtime/pf_*.cpp` are used strictly offline during decompilation to disassemble and verify native C++20 routines against the retail ARM60 executables.

## Disc Image

Both **USA** and **Europe** retail 3DO disc images are supported (their executables `p`, `p1e`, `launchme`, `CinepakSubroutine`, and `SpeechSubroutine` share identical code & symbol layouts).

Supply your own retail disc image (`.bin`/`.cue`, `.img`, `.iso`, or extracted directory).

## Building

### Linux (`x86_64`)
```sh
cmake --preset linux-x64
cmake --build --preset linux-x64

# Verify disc image
./build/linux-x64/immercenary --disc "path/to/Immercenary.bin" --check-disc

# Run flatscreen or PCVR
./build/linux-x64/immercenary --disc "path/to/Immercenary.bin" --flat
./build/linux-x64/immercenary --disc "path/to/Immercenary.bin" --vr
```

### Windows (`x86_64`)
Requires CMake 3.22+, Ninja, Vulkan SDK, and Clang or MSVC:
```sh
cmake --preset windows-x64
cmake --build --preset windows-x64
```

### Meta Quest 3 (and Steam Frame Lepton)
```sh
# Build APK, install via adb, and optionally push the disc image
./scripts/deploy_quest3.sh --push-disc
```

### Steam Frame Native Linux ARM64
```sh
cmake --preset linux-arm64-steamframe
cmake --build --preset linux-arm64-steamframe
```
