#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/build/dist"
rm -rf "${DIST_DIR}"
mkdir -p "${DIST_DIR}/linux-x64" "${DIST_DIR}/android-quest3-steamframe"

echo "[1/3] Building Linux x64 Release..."
cmake --preset linux-x64-release -S "${ROOT_DIR}"
cmake --build --preset linux-x64-release --target immercenary
cp "${ROOT_DIR}/build/linux-x64-release/immercenary" "${DIST_DIR}/linux-x64/immercenary"
# Bundle OpenXR loader shared lib if built via FetchContent
if compgen -G "${ROOT_DIR}/build/linux-x64-release/_deps/openxr_sdk-build/src/loader/libopenxr_loader.so*" > /dev/null; then
    cp -a "${ROOT_DIR}"/build/linux-x64-release/_deps/openxr_sdk-build/src/loader/libopenxr_loader.so* "${DIST_DIR}/linux-x64/"
fi

echo "[2/3] Building Android ARM64 APK (Quest 3 + Steam Frame Lepton)..."
JAVA_HOME="${JAVA_HOME:-$HOME/Android/jdk-17}" \
ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}" \
    "${ROOT_DIR}/platforms/android/gradlew" -p "${ROOT_DIR}/platforms/android" assembleDebug --no-daemon
cp "${ROOT_DIR}/platforms/android/app/build/outputs/apk/debug/app-debug.apk" \
   "${DIST_DIR}/android-quest3-steamframe/immercenary-vr-arm64.apk"

echo "[3/3] Writing clean user distribution notes (NO copyrighted game assets included)..."
cat > "${DIST_DIR}/README-DIST.txt" << 'EOF'
Immercenary Native C++20 Decompilation & 6DoF VR Port
=====================================================

IMPORTANT: No copyrighted 3DO game assets or BIOS files are bundled.
Supply your own legally owned retail Immercenary (USA or Europe) 3DO disc image
(.bin/.img/.iso) or extracted disc folder.

Linux x64 (Flatscreen & PCVR OpenXR):
  ./linux-x64/immercenary --disc "/path/to/Immercenary.bin"           # Flatscreen (Title Menu)
  ./linux-x64/immercenary --disc "/path/to/Immercenary.bin" --vr      # OpenXR PCVR
  ./linux-x64/immercenary --disc "/path/to/Immercenary.bin" --120hz   # Enable 120 FPS high-refresh mode
  ./linux-x64/immercenary --disc "/path/to/Immercenary.bin" --direct  # Jump straight to Overworld

Meta Quest 3 & Valve Steam Frame (Lepton Android 11+ ARM64 APK):
  1. Install: adb install -r android-quest3-steamframe/immercenary-vr-arm64.apk
  2. Push your retail disc image to:
     /sdcard/Android/data/org.immercenary.vr/files/immercenary.bin
     (or /sdcard/Immercenary/immercenary.bin)
  3. Launch "Immercenary VR" from Unknown Sources.
  4. Optional 120 FPS Mode: toggle "FPS MODE: 120 HZ" on the Title Menu.

Controls:
  Desktop: WASD move, Mouse look, LMB/Space fire, Q/E/Wheel weapon cycle,
           1/2/3 slots, Tab radar size, P pause, T DOAsys Spire, M momentum toggle, F12 120 FPS toggle
  VR:      Left stick move, Right stick 30-deg snap turn, Right trigger fire (6DoF hand aim),
           Right A weapon cycle, Right B radar size, Left grip sprint, Left Menu pause,
           Left wrist diegetic HUD & radar
EOF

echo "Release packages ready in: ${DIST_DIR}"
ls -lh "${DIST_DIR}/linux-x64/immercenary" "${DIST_DIR}/android-quest3-steamframe/immercenary-vr-arm64.apk"
