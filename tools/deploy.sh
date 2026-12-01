#!/usr/bin/env bash
# Sends build/nx/futurama_nx.nro to the Switch and shows its stdout. On the Switch: hbmenu open, press Y (netloader).
# From the repository root (Windows cmd); -p publishes nxlink's stdout server port so the Switch can connect back:
#   docker run --rm -it -p 28771:28771 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/deploy.sh [ip]
#
# The .nro lands at sdmc:/switch/futurama_nx/futurama_nx.nro (netloader paths are relative to sdmc:/switch/) and
# starts at once; its log also stays in sdmc:/switch/futurama_nx/log.txt. The .elf of every deployed build is kept
# in build/deployed/ for crash reports: aarch64-none-elf-addr2line -e build/deployed/<time>.elf <pc>.
# The app's dev loop (src/nx/NxDevLoop.h, on when sdmc:/switch/futurama_nx/devloop.txt exists) speaks the same
# protocol: while the previous build waits, it takes the new one and starts it, so no one has to open the netloader.
#   --ftp       upload over FTP instead (port 5000, e.g. ftpd / sys-ftpd), no launch, no stdout
#   --wait N    stop listening to the app's stdout after N seconds (default: until the app quits)
#   --autotest S  a test script for the run (src/nx/NxAutotest.h), e.g. shot_every:120,press:600:START,quit:1800:
#               uploaded over FTP as autotest.txt (sphaira cuts launch arguments at about 250 characters); the run
#               deletes it
#   --autotest-arg S  the same script as a launch argument (autotest=S) instead: no FTP needed (FTP is down while
#               the app waits in its dev loop), but sphaira cuts launch arguments at about 250 characters
#   --aspect A  the canvas's aspect for this run (aspect=A: 16:9 or 4:3), over config.ini's
#   --last      no dev loop in this run: it ends in the menu (the Switch handed back)
#   --diag      the renderer's bring-up checks (DkDevice::SetDiagnostics)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NRO="$ROOT/build/nx/futurama_nx.nro"
ELF="$ROOT/build/nx/futurama_nx.elf"
IP="192.168.1.107"
FTP=0
WAIT=0
AUTOTEST=""
AUTOTEST_ARG=""
LAST=""
DIAG=""
ASPECT=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --ftp) FTP=1 ;;
        --wait) WAIT="$2"; shift ;;
        --autotest) AUTOTEST="$2"; shift ;;
        --autotest-arg) AUTOTEST_ARG="autotest=$2"; shift ;;
        --aspect) ASPECT="aspect=$2"; shift ;;
        --last) LAST="nodevloop" ;;
        --diag) DIAG="diag" ;;
        *) IP="$1" ;;
    esac
    shift
done

ARGS=()
extra="$(echo "$LAST $DIAG $ASPECT $AUTOTEST_ARG" | xargs)"
[[ -n "$extra" ]] && ARGS=(--args "$extra")

[[ -f "$NRO" ]] || { echo "$NRO missing: run tools/build.sh first" >&2; exit 1; }
mkdir -p "$ROOT/build/deployed"
cp "$ELF" "$ROOT/build/deployed/$(date +%Y%m%d-%H%M%S).elf"

if [[ -n "$AUTOTEST" ]]; then
    printf '%s\n' "$AUTOTEST" | tr ',:' '\n ' > "$ROOT/build/autotest.txt"
    curl -s --show-error --max-time 30 -T "$ROOT/build/autotest.txt" "ftp://$IP:5000/switch/futurama_nx/autotest.txt" ||
        { echo "autotest.txt upload failed (is FTP up?)" >&2; exit 1; }
fi

if [[ $FTP -eq 1 ]]; then
    curl --ftp-create-dirs -T "$NRO" "ftp://$IP:5000/switch/futurama_nx/"
else
    # (unbuffered: the app's output shows as it comes, and none is lost if nxlink is killed; the timeout is on nxlink
    # itself, so no nxlink outlives the script and keeps port 28771)
    limit=()
    [[ "$WAIT" != 0 ]] && limit=(timeout -k 5 "$WAIT")
    "${limit[@]}" stdbuf -o0 -e0 nxlink -a "$IP" -r 5 -p futurama_nx/futurama_nx.nro "${ARGS[@]}" -s "$NRO"
fi
