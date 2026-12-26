#!/bin/sh
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "$#" -eq 0 ]; then
    "$HERE/floppaminer" --list-devices
    status=$?
    echo
    echo "FloppaMiner is ready. Run ./run.sh --help for every option, ./run.sh --benchmark-all"
    echo "for a local benchmark, or edit and start one of the launchers in examples/."
    exit "$status"
fi
exec "$HERE/floppaminer" "$@"
