#!/usr/bin/env bash
# Builds build/nx/futurama_nx.nro inside the devkitPro image. From the repository root (Windows cmd):
#   docker run --rm --cpus=12 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/build.sh -j12
# Extra arguments go to cmake --build (default -j12).
#
# base/ is never edited: it is copied to build/base, the files the patches touch get their CRLF stripped (a Windows
# checkout with core.autocrlf has CRLF, the patches are LF), and patches/*.patch are applied. The copy is redone only
# when the submodule's files or the patches change (build/base.stamp), so rebuilds stay incremental.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build"
BASE="$BUILD/base"
STAMP="$BUILD/base.stamp"

# (git refuses a repository owned by another user: the bind mount's files are not root's)
git config --global --add safe.directory '*'

mkdir -p "$BUILD"
stamp="$( (git -C "$ROOT/base" rev-parse HEAD; git -C "$ROOT/base" status --porcelain; cat "$ROOT"/patches/*.patch) \
          | sha1sum | cut -d' ' -f1)"
if [[ ! -f "$STAMP" || "$(cat "$STAMP")" != "$stamp" ]]; then
    echo "-- preparing $BASE"
    rsync -a --delete --exclude .git "$ROOT/base/" "$BASE/"
    for p in "$ROOT"/patches/*.patch; do
        for f in $(grep -E '^\+\+\+ b/' "$p" | cut -c7-); do
            sed -i 's/\r$//' "$BASE/$f"
        done
        echo "-- applying $(basename "$p")"
        patch -d "$BASE" -p1 --forward --no-backup-if-mismatch < "$p"
    done
    echo "$stamp" > "$STAMP"
fi

cmake -S "$ROOT" -B "$BUILD/nx" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DFUT_BASE_DIR="$BASE"
if [[ $# -eq 0 ]]; then set -- -j12; fi
cmake --build "$BUILD/nx" "$@"
ls -l "$BUILD/nx/futurama_nx.nro"
