#!/usr/bin/env bash
# Uploads the extracted disc (gamefolder/, ~1.8 GB) once over FTP to sdmc:/switch/futurama_nx/game/.
# On the Switch: an FTP server on port 5000 (ftpd / sys-ftpd). From the repository root (Windows cmd):
#   docker run --rm -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/upload_game.sh [ip]
# A file whose size on the Switch already matches is skipped, so an interrupted upload can be re-run.
# FTP_USER=user:password for a server that refuses anonymous logins.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/gamefolder"
IP="${1:-192.168.1.107}"
URL="ftp://$IP:5000/switch/futurama_nx/game"
AUTH=()
[[ -n "${FTP_USER:-}" ]] && AUTH=(--user "$FTP_USER")

[[ -f "$SRC/default.xbe" ]] || { echo "$SRC/default.xbe missing: put the extracted disc in gamefolder/" >&2; exit 1; }

cd "$SRC"
find . -type f -printf '%P\n' | sort | while IFS= read -r f; do
    local_size=$(stat -c %s "$f")
    # (a missing file: curl exits 9, so the size stays empty)
    remote_size=$( (curl -sI "${AUTH[@]}" "$URL/$f" < /dev/null 2>/dev/null || true) | tr -d '\r' \
                   | awk '/^Content-Length:/ {print $2}')
    if [[ "$remote_size" == "$local_size" ]]; then
        echo "skip $f"
        continue
    fi
    echo "put  $f ($((local_size >> 20)) MB)"
    curl -s --show-error --ftp-create-dirs "${AUTH[@]}" -T "$f" "$URL/$f" < /dev/null
done
echo "done"
