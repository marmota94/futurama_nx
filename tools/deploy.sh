#!/usr/bin/env bash
# Sends build/nx/futurama_nx.nro to the Switch and shows its stdout. On the Switch: hbmenu open, press Y (netloader).
# From the repository root (Windows cmd); -p publishes nxlink's stdout server port so the Switch can connect back:
#   docker run --rm -it -p 28771:28771 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/deploy.sh [ip]
#
# The .nro lands at sdmc:/switch/futurama_nx/futurama_nx.nro (netloader paths are relative to sdmc:/switch/) and
# starts at once; its log also stays in sdmc:/switch/futurama_nx/log.txt. The .elf of every deployed build is kept
# in build/deployed/ for crash reports: aarch64-none-elf-addr2line -e build/deployed/<time>.elf <pc>.
#   --ftp   upload over FTP instead (port 5000, e.g. ftpd / sys-ftpd), no launch, no stdout
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NRO="$ROOT/build/nx/futurama_nx.nro"
ELF="$ROOT/build/nx/futurama_nx.elf"
IP="192.168.1.107"
FTP=0
for a in "$@"; do
    case "$a" in
        --ftp) FTP=1 ;;
        *) IP="$a" ;;
    esac
done

[[ -f "$NRO" ]] || { echo "$NRO missing: run tools/build.sh first" >&2; exit 1; }
mkdir -p "$ROOT/build/deployed"
cp "$ELF" "$ROOT/build/deployed/$(date +%Y%m%d-%H%M%S).elf"

if [[ $FTP -eq 1 ]]; then
    curl --ftp-create-dirs -T "$NRO" "ftp://$IP:5000/switch/futurama_nx/"
else
    # (unbuffered: the app's output shows as it comes, and none is lost if nxlink is killed)
    stdbuf -o0 -e0 nxlink -a "$IP" -p futurama_nx/futurama_nx.nro -s "$NRO"
fi
