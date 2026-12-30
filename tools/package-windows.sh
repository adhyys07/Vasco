#!/usr/bin/env bash
# Build a portable Windows distribution from the exact built executable.
set -euo pipefail
exe="${1:?Executable path required}"
archive="${2:?Output zip path required}"
: "${MINGW_PREFIX:?Run inside the MSYS2 UCRT64 environment}"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
cp "$exe" "$stage/minibrowser.exe"

declare -a pending=("$stage/minibrowser.exe")
declare -A packaged=()
declare -A packages=()
add_dll() {
    local name="$1" key
    key="${name,,}"
    if [[ -n ${packaged[$key]+x} ]]; then return; fi
    if [[ -f "$MINGW_PREFIX/bin/$name" ]]; then
        cp "$MINGW_PREFIX/bin/$name" "$stage/$name"
        packaged[$key]=1
        pending+=("$stage/$name")
        local owner
        owner=$(pacman -Qoq "$MINGW_PREFIX/bin/$name")
        packages[$owner]=1
    elif [[ -f "/c/Windows/System32/$name" || "$key" == api-ms-win-* || "$key" == ext-ms-win-* ]]; then
        packaged[$key]=1
    else
        echo "Unresolved runtime dependency: $name" >&2
        exit 1
    fi
}

# SDL2-compat loads SDL3 dynamically; it may not appear in the PE import table.
add_dll SDL3.dll
for ((i=0; i<${#pending[@]}; i++)); do
    imports=$(objdump -p "${pending[i]}" | awk '/DLL Name:/ {print $3}')
    while IFS= read -r dll; do
        [[ -z "$dll" ]] || add_dll "$dll"
    done <<< "$imports"
done

# Include attribution and versions of the bundled runtime packages.
mkdir -p "$stage/licenses"
for pkg in "${!packages[@]}"; do
    pacman -Q "$pkg"
    while IFS= read -r file; do
        if [[ -f "$file" ]]; then
            mkdir -p "$stage/licenses/$pkg"
            cp "$file" "$stage/licenses/$pkg/$(basename "$file")"
        fi
    done < <(pacman -Qlq "$pkg" | grep '/share/licenses/' || true)
done | sort > "$stage/runtime-packages.txt"
cp README.md "$stage/README.md"
mkdir -p "$(dirname "$archive")"
bsdtar -a -cf "$archive" -C "$stage" .
