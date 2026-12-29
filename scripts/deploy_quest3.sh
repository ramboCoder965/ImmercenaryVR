#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export JAVA_HOME="${JAVA_HOME:-$HOME/Android/jdk-17}"
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/platform-tools:$HOME/.local/bin:$PATH"

PUSH_DISC=0
for arg in "$@"; do
    if [[ "$arg" == "--push-disc" ]]; then
        PUSH_DISC=1
    fi
done

cd "$ROOT_DIR/platforms/android"
if [[ ! -f local.properties ]]; then
    printf "sdk.dir=%s\ncmake.dir=/usr\n" "$ANDROID_HOME" > local.properties
fi
./gradlew assembleDebug

APK="$ROOT_DIR/platforms/android/app/build/outputs/apk/debug/app-debug.apk"
echo "Built APK: $APK"

if adb get-state >/dev/null 2>&1; then
    echo "Installing APK onto connected Quest 3 / Android device..."
    adb install -r "$APK"
    if compgen -G "$ROOT_DIR/build/models/char_*.im3d" >/dev/null 2>&1; then
        echo "Pushing 3D rigged character models to device..."
        adb shell mkdir -p /sdcard/Android/data/org.immercenary.vr/files/models
        adb push "$ROOT_DIR"/build/models/char_*.im3d /sdcard/Android/data/org.immercenary.vr/files/models/
        adb shell chmod 755 /storage/emulated/0/Android/data/org.immercenary.vr/files/models
    fi
    if [[ "$PUSH_DISC" -eq 1 ]]; then
        DISC_IMG="$ROOT_DIR/build/disc-eu-img/Immercenary (Europe).bin"
        if [[ -f "$DISC_IMG" ]]; then
            echo "Pushing disc image to device..."
            adb shell mkdir -p /sdcard/Android/data/org.immercenary.vr/files
            adb push "$DISC_IMG" /sdcard/Android/data/org.immercenary.vr/files/immercenary.bin
        else
            echo "Disc image not found at $DISC_IMG" >&2
            exit 1
        fi
    fi
    echo "Launching Immercenary VR..."
    adb shell am start -n org.immercenary.vr/android.app.NativeActivity
else
    echo "No adb device connected. Connect Quest 3 and re-run to install."
fi
