#!/bin/sh
set -u

MINER="${MINER:-}"
WORKER="YOUR_WORKER"
WALLET_ZEPH="YOUR_ZEPH_ADDRESS"
CPU_THREADS="auto"
CPU_MODE="auto"
CPU_MEMORY_LIMIT="4096"

if [ "$WALLET_ZEPH" = "YOUR_ZEPH_ADDRESS" ] || [ "$WORKER" = "YOUR_WORKER" ]; then
    echo "Edit all YOUR_* values at the top of this file before starting." >&2
    exit 2
fi

if [ -z "$MINER" ]; then
    HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
    for candidate in "$HERE/floppaminer" "$HERE/../floppaminer" "$HERE/../../floppaminer"; do
        if [ -x "$candidate" ]; then MINER=$candidate; break; fi
    done
fi
if [ -z "$MINER" ]; then MINER=$(command -v floppaminer 2>/dev/null || true); fi
if [ -z "$MINER" ] || [ ! -x "$MINER" ]; then
    echo "floppaminer was not found. Set MINER to the path of the floppaminer executable." >&2
    exit 2
fi

exec "$MINER" \
    "--algo=randomx" \
    "--device=cpu" \
    "--cpu-threads=${CPU_THREADS}" \
    "--cpu-reserve-threads=2" \
    "--cpu-mode=${CPU_MODE}" \
    "--cpu-memory-limit=${CPU_MEMORY_LIMIT}" \
    "--url=stratum+ssl://zeph.2miners.com:12222" \
    "--url=stratum+ssl://us-zeph.2miners.com:12222" \
    "--url=stratum+ssl://asia-zeph.2miners.com:12222" \
    "--user=${WALLET_ZEPH}.${WORKER}" \
    "--pass=x"
