#!/bin/zsh
# Run from the repository root: zsh android/runsample.zsh Demo1
set -e

if [[ $# -ne 1 || ! $1 =~ ^[A-Za-z][A-Za-z0-9_]*$ ]]; then
    echo "Usage: zsh ./runsample.zsh Demo1" >&2
    exit 2
fi

sample=$1
cd -- "${0:A:h}"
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
if [[ -x "$studio_java/bin/java" ]]; then
    export JAVA_HOME="$studio_java"
else
    echo "Android Studio Java runtime was not found: $studio_java" >&2
    exit 1
fi

local_sdk=
if [[ -f local.properties ]]; then
    local_sdk="$(sed -n 's/^sdk\.dir=//p' local.properties | head -n 1)"
fi
if [[ -n "$local_sdk" ]]; then
    # local.properties is the SDK selected by this Android Studio project.
    local_sdk="${local_sdk//\\:/:}"
    local_sdk="${local_sdk//\\\\/\\}"
    sdk_root="$local_sdk"
else
    sdk_root="$HOME/Library/Android/sdk"
fi
adb_path="$sdk_root/platform-tools/adb"
if [[ ! -x "$adb_path" ]]; then
    echo "Android Studio adb was not found: $adb_path" >&2
    exit 1
fi
export ANDROID_HOME="$sdk_root"
export ANDROID_SDK_ROOT="$sdk_root"
printf 'Android SDK: %s\nJava runtime: %s\n' "$sdk_root" "$studio_java"

devices="$("$adb_path" devices)" || {
    adb_status=$?
    printf 'adb devices failed with exit code %s. See the ADB output above.\n' "$adb_status" >&2
    exit "$adb_status"
}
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
    echo "Android did not report a successful launch for $sample." >&2
    exit 1
fi
