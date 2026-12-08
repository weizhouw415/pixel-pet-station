#!/bin/bash
set -euo pipefail

source_dir="$(cd "$(dirname "$0")" && pwd)"
bundle="${1:?Pass the destination app bundle path as the first argument}"
cache="$(mktemp -d "${TMPDIR:-/tmp}/pixel-pet-desktop-swift.XXXXXX")"
trap 'rm -rf -- "$cache"' EXIT
mkdir -p "$bundle/Contents/MacOS"
cp "$source_dir/Info.plist" "$bundle/Contents/Info.plist"
CLANG_MODULE_CACHE_PATH="$cache" xcrun swiftc -module-cache-path "$cache" "$source_dir/PixelPetDesktop.swift" \
    -O -o "$bundle/Contents/MacOS/PixelPetDesktop"
codesign --force --sign "${PIXEL_PET_CODESIGN_ID:--}" "$bundle"
