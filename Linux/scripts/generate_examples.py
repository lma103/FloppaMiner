#!/usr/bin/env python3

from __future__ import annotations

import argparse
import importlib.util
from pathlib import Path
import re
import sys

LINUX = Path(__file__).resolve().parents[1]
WINDOWS = LINUX.parent / "Windows"

_spec = importlib.util.spec_from_file_location("floppa_windows_examples", WINDOWS / "scripts" / "generate_examples.py")
windows = importlib.util.module_from_spec(_spec)
sys.modules[_spec.name] = windows
_spec.loader.exec_module(windows)

PLACEHOLDER = re.compile(r"%([A-Z_]+)%")


def shell_arg(arg: str) -> str:
    return '"' + PLACEHOLDER.sub(r"${\1}", arg) + '"'


def render(gpu, cpu) -> bytes:
    if gpu is None and cpu is None:
        raise ValueError("At least one mining session is required.")
    if gpu is not None:
        windows.supported_coin(gpu.symbol, "gpu")
    if cpu is not None:
        windows.supported_coin(cpu.symbol, "cpu")
    if gpu is not None and cpu is not None and gpu.symbol == cpu.symbol:
        raise ValueError("Dual syntax is GPUCOIN+CPUCOIN, with two different coins.")
    coins = [coin for coin in (gpu, cpu) if coin is not None]
    lines = [
        "#!/bin/sh",
        "set -u",
        "",
        'MINER="${MINER:-}"',
        'WORKER="YOUR_WORKER"',
    ]
    lines += [f'WALLET_{coin.symbol}="YOUR_{coin.symbol}_ADDRESS"' for coin in coins]
    if gpu is not None:
        lines += ['BACKEND="auto"', 'INTENSITY="80"']
    if cpu is not None:
        lines += ['CPU_THREADS="auto"', f'CPU_MODE="{cpu.cpu_mode}"', f'CPU_MEMORY_LIMIT="{cpu.cpu_memory_limit}"']
    guards = [f'[ "$WALLET_{coin.symbol}" = "YOUR_{coin.symbol}_ADDRESS" ]' for coin in coins]
    guards.append('[ "$WORKER" = "YOUR_WORKER" ]')
    lines += [
        "",
        "if " + " || ".join(guards) + "; then",
        '    echo "Edit all YOUR_* values at the top of this file before starting." >&2',
        "    exit 2",
        "fi",
        "",
        'if [ -z "$MINER" ]; then',
        '    HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)',
        '    for candidate in "$HERE/floppaminer" "$HERE/../floppaminer" "$HERE/../../floppaminer"; do',
        '        if [ -x "$candidate" ]; then MINER=$candidate; break; fi',
        "    done",
        "fi",
        'if [ -z "$MINER" ]; then MINER=$(command -v floppaminer 2>/dev/null || true); fi',
        'if [ -z "$MINER" ] || [ ! -x "$MINER" ]; then',
        '    echo "floppaminer was not found. Set MINER to the path of the floppaminer executable." >&2',
        "    exit 2",
        "fi",
        "",
    ]
    args = windows.dual_args(gpu, cpu) if gpu is not None and cpu is not None else \
        windows.single_args(gpu if gpu is not None else cpu, "gpu" if gpu is not None else "cpu")
    lines += ['exec "$MINER" \\'] + [f"    {shell_arg(arg)}" + (" \\" if i < len(args) - 1 else "")
                                      for i, arg in enumerate(args)]
    lines += [""]
    return "\n".join(lines).encode("ascii")


def all_generated_files() -> dict[str, bytes]:
    result: dict[str, bytes] = {}
    for name in windows.all_generated_files():
        folder, stem = name.rsplit("/", 1)
        stem = stem[:-len(".bat")]
        parts = stem.split("_")[1:]
        if folder == "dual":
            gpu = windows.supported_coin(parts[0], "gpu")
            cpu = windows.supported_coin(parts[1], "cpu")
            content = render(gpu, cpu)
        elif len(parts) == 2 and parts[1] == "cpu":
            content = render(None, windows.supported_coin(parts[0], "cpu"))
        else:
            coin = windows.COINS[parts[0]]
            content = render(coin, None) if coin.gpu else render(None, coin)
        result[f"{folder}/{stem}.sh"] = content
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=LINUX / "examples")
    parser.add_argument("--check", action="store_true", help="Check exact output without modifying any file.")
    args = parser.parse_args(argv)
    files = all_generated_files()
    differences = []
    for name, content in files.items():
        path = args.output / name
        if args.check:
            if not path.is_file() or path.read_bytes() != content or not path.stat().st_mode & 0o111:
                differences.append(name)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            path.chmod(0o755)
    if differences:
        print("Missing or outdated examples: " + ", ".join(differences), file=sys.stderr)
        return 1
    print(f"{'Checked' if args.check else 'Generated'} {len(files)} Linux example(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
