#!/bin/sh
set -u

MINER="${MINER:-}"
WORKER="YOUR_WORKER"
WALLET_IRON="YOUR_IRON_ADDRESS"
WALLET_XMR="YOUR_XMR_ADDRESS"
BACKEND="auto"
INTENSITY="80"
CPU_THREADS="auto"
CPU_MODE="auto"
CPU_MEMORY_LIMIT="4096"

if [ "$WALLET_IRON" = "YOUR_IRON_ADDRESS" ] || [ "$WALLET_XMR" = "YOUR_XMR_ADDRESS" ] || [ "$WORKER" = "YOUR_WORKER" ]; then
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
    "--gpu-algo=fishhash" \
    "--device=gpu" \
    "--backend=${BACKEND}" \
    "--gpu-intensity=${INTENSITY}" \
    "--gpu-url=stratum+tcp://de.ironfish.herominers.com:1145" \
    "--gpu-url=stratum+tcp://fi.ironfish.herominers.com:1145" \
    "--gpu-url=stratum+tcp://us.ironfish.herominers.com:1145" \
    "--gpu-user=${WALLET_IRON}.${WORKER}" \
    "--gpu-pass=x" \
    "--cpu-algo=randomx" \
    "--cpu-threads=${CPU_THREADS}" \
    "--cpu-reserve-threads=2" \
    "--cpu-mode=${CPU_MODE}" \
    "--cpu-memory-limit=${CPU_MEMORY_LIMIT}" \
    "--cpu-url=stratum+tcp://pool.supportxmr.com:3333" \
    "--cpu-url=stratum+tcp://gulf.moneroocean.stream:10004" \
    "--cpu-url=stratum+tcp://mine.c3pool.com:13333" \
    "--cpu-user=${WALLET_XMR}" \
    "--cpu-pass=${WORKER}"
