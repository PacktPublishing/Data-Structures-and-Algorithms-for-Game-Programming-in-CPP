#!/bin/zsh
# Run from android/: zsh ./runsample.zsh Demo1
set -e

if [[ $# -ne 1 || ! $1 =~ ^[A-Za-z][A-Za-z0-9_]*$ ]]; then
    echo "Usage: zsh ./runsample.zsh Demo1" >&2
    exit 2
fi

sample=$1
cd "$(dirname "$0")"
if ! awk -v sample="$sample" '
    /set\(KNIGHT_SAMPLE_DIRS/ { samples = 1; next }
    samples && /\)/ { exit }
    samples {
        for (i = 1; i <= NF; i++) {
            if ($i == sample) { found = 1; exit }
        }
    }
    END { exit !found }
' ../Knight/CMakeLists.txt; then
    echo "Unknown sample: $sample" >&2
    exit 2
fi

studio_java='/Applications/Android Studio.app/Contents/jbr/Contents/Home'
if [[ -z "${JAVA_HOME:-}" && -x "$studio_java/bin/java" ]]; then
    export JAVA_HOME="$studio_java"
fi

adb_path="$(command -v adb || true)"
local_sdk=
if [[ -f local.properties ]]; then
    local_sdk="$(sed -n 's/^sdk\.dir=//p' local.properties | head -n 1)"
fi
if [[ -z "$adb_path" ]]; then
    for sdk_root in "$local_sdk" "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Library/Android/sdk"; do
        if [[ -n "$sdk_root" && -x "$sdk_root/platform-tools/adb" ]]; then
            adb_path="$sdk_root/platform-tools/adb"
            export ANDROID_HOME="${ANDROID_HOME:-$sdk_root}"
            break
        fi
    done
fi
if [[ -z "$adb_path" ]]; then
    echo "adb was not found. Install Android SDK Platform-Tools or configure local.properties." >&2
    exit 1
fi

devices="$("$adb_path" devices)"
if ! serial="$(printf '%s\n' "$devices" | awk '$2 == "device" { serial = $1; count++ } END { if (count == 1) print serial; else exit 1 }')"; then
    echo "Connect exactly one authorized Android device." >&2
    printf '%s\n' "$devices" >&2
    exit 1
fi

sed -i '' "s/^knightGame=.*/knightGame=$sample/" gradle.properties
./gradlew :app:assembleDebug "-PknightGame=$sample" --no-parallel
"$adb_path" -s "$serial" install -r -t app/build/outputs/apk/debug/app-debug.apk
"$adb_path" -s "$serial" shell am force-stop com.knight.cookbook
launch_output="$("$adb_path" -s "$serial" shell am start -W -n com.knight.cookbook/.KnightActivity)"
printf '%s\n' "$launch_output"
if [[ "$launch_output" != *'Status: ok'* ]]; then
    exit 1
fi
