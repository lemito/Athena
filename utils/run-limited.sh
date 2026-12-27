#!/usr/bin/env bash
# Bound a local build/test process tree without changing global OS settings.
set -euo pipefail
if [[ $# -eq 0 ]]; then
    printf '%s\n' 'Usage: bash utils/run-limited.sh COMMAND [ARG ...]' >&2
    exit 2
fi
if [[ ! -r /proc/meminfo ]]; then
    printf '%s\n' 'Memory-limited runs require Linux /proc/meminfo.' >&2
    exit 2
fi
athena_available_kib=$(awk '$1 == "MemAvailable:" {print $2}' /proc/meminfo)
if [[ ! "$athena_available_kib" =~ ^[0-9]+$ ]] || (( athena_available_kib < 3145728 )); then
    printf '%s\n' 'Not starting. This profile needs 3 GiB available RAM for a 1.5 GiB process limit and 1.5 GiB host reserve.' >&2
    exit 2
fi
if ! command -v systemd-run >/dev/null 2>&1; then
    printf '%s\n' 'systemd-run is required. No unrestricted fallback is started.' >&2
    exit 2
fi
exec systemd-run --user --scope --quiet \
    --property=MemoryAccounting=yes \
    --property=MemoryHigh=1G \
    --property=MemoryMax=1536M \
    --property=MemorySwapMax=0 \
    --property=CPUQuota=100% \
    -- "$@"
