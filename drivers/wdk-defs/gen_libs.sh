#!/usr/bin/env bash
# Generate ARM64 COFF import libraries (*.lib) from text .def files using llvm-dlltool.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$DIR/../wdk-arm64/lib}"
DLLTOOL="${LLVM_DLLTOOL:-llvm-dlltool}"

mkdir -p "$OUT"
for def in "$DIR"/*.def; do
    base="$(basename "$def" .def)"
    "$DLLTOOL" -m arm64 -d "$def" -l "$OUT/$base.lib"
    echo "[OK] $OUT/$base.lib"
done
