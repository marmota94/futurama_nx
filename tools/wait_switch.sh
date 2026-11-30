#!/usr/bin/env bash
# Waits until no Switch test is running from this PC (no container named fn-run or mh-ab, none running nxlink) for
# 10 s, up to 15 min. The Switch is shared with the manhunt port's sessions: one run at a time. Exit 1 on timeout.
D="${DOCKER:-docker}"
busy() { "$D" ps --format '{{.Names}} {{.Command}}' | grep -qE '^(fn-run|mh-ab) |nxlink'; }
free=0
for _ in $(seq 1 180); do
    if busy; then free=0; else free=$((free + 1)); [[ $free -ge 2 ]] && exit 0; fi
    sleep 5
done
echo "the Switch is still busy" >&2
exit 1
