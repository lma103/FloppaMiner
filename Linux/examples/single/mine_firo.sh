#!/bin/sh
set -u

MINER="${MINER:-}"
WORKER="YOUR_WORKER"
WALLET_FIRO="YOUR_FIRO_ADDRESS"
BACKEND="auto"
INTENSITY="80"

if [ "$WALLET_FIRO" = "YOUR_FIRO_ADDRESS" ] || [ "$WORKER" = "YOUR_WORKER" ]; then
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
    "--algo=firopow" \
    "--device=gpu" \
    "--backend=${BACKEND}" \
    "--intensity=${INTENSITY}" \
    "--url=stratum+tcp://firo.cedric-crispin.com:4064" \
    "--user=${WALLET_FIRO}.${WORKER}" \
    "--pass=x"
