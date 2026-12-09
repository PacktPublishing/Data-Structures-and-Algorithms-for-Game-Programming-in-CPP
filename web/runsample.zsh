#!/bin/zsh
# Run from web/: zsh ./runsample.zsh Demo1
set -e

if [[ $# -ne 1 || ! $1 =~ ^[A-Za-z][A-Za-z0-9_]*$ ]]; then
    echo "Usage: zsh ./runsample.zsh Demo1" >&2
    exit 2
fi

sample=$1
script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(dirname "$script_dir")"
toolchain=upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake

emscripten_ready() {
    [[ -n "${EMSDK:-}" && -f "$EMSDK/$toolchain" ]] &&
        command -v emcc >/dev/null && command -v emrun >/dev/null
}

if ! emscripten_ready; then
    emsdk_command="$(command -v emsdk || true)"
    activation_script=
    for sdk_root in "${EMSDK:-}" "$repo_root/emsdk" "$repo_root/../emsdk" \
        "$HOME/emsdk" "${emsdk_command%/*}"; do
        if [[ -n "$sdk_root" && -f "$sdk_root/emsdk_env.sh" ]]; then
            activation_script="$(cd "$sdk_root" && pwd)/emsdk_env.sh"
            break
        fi
    done
    if [[ -z "$activation_script" ]]; then
        echo "emsdk_env.sh was not found. Set EMSDK to the SDK installation directory." >&2
        exit 1
    fi
    source "$activation_script"
    if ! emscripten_ready; then
        echo "Emscripten activation did not provide the toolchain, emcc, and emrun." >&2
        exit 1
    fi
fi

cd "$repo_root"
cmake --preset web-debug "-DKNIGHT_GAME=$sample"
cmake --build --preset web-debug --target "$sample"

html="$repo_root/out/build/web-debug/bin/$sample.html"
if [[ ! -f "$html" ]]; then
    echo "HTML was not produced at $html" >&2
    exit 1
fi
cd "$script_dir"
echo "Opening the sample in your browser. Press Ctrl+C to stop the server."
exec emrun "$html"
