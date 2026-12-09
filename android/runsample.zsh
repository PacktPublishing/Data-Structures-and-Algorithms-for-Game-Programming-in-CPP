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

# Android Studio's bundled Java runtime. Set ANDROID_STUDIO_HOME to the Android Studio app (for
# example "/Applications/Android Studio.app") to choose one; otherwise the installed copy is
# looked up: by Spotlight wherever it is, then in the usual Applications folders.
studio_jbr_of() { print -r -- "$1/Contents/jbr/Contents/Home" }
if [[ -n "${ANDROID_STUDIO_HOME:-}" ]]; then
    studio_java="$(studio_jbr_of "$ANDROID_STUDIO_HOME")"
    if [[ ! -x "$studio_java/bin/java" ]]; then
        echo "ANDROID_STUDIO_HOME is $ANDROID_STUDIO_HOME, but it has no Contents/jbr/Contents/Home/bin/java." >&2
        exit 1
    fi
else
    studio_candidates=()
    if (( $+commands[mdfind] )); then
        # Stable and preview builds (com.google.android.studio-EAP) share the bundle ID prefix.
        studio_candidates+=("${(@f)$(mdfind "kMDItemCFBundleIdentifier == 'com.google.android.studio*'" 2>/dev/null)}")
    fi
    studio_candidates+=("/Applications/Android Studio.app" "$HOME/Applications/Android Studio.app")
    studio_java=
    for studio in "${studio_candidates[@]}"; do
        [[ -n "$studio" ]] || continue
        if [[ -x "$(studio_jbr_of "$studio")/bin/java" ]]; then
            studio_java="$(studio_jbr_of "$studio")"
            break
        fi
    done
    if [[ -z "$studio_java" ]]; then
        echo "Android Studio's Java runtime (Contents/jbr/Contents/Home/bin/java) was not found. Checked:" >&2
        printf '  %s\n' "${studio_candidates[@]}" >&2
        echo 'Set ANDROID_STUDIO_HOME to the Android Studio app, for example "/Applications/Android Studio.app".' >&2
        exit 1
    fi
fi
export JAVA_HOME="$studio_java"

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
