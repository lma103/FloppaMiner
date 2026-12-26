# FloppaMiner

A C++17 miner for KawPow, FiroPoW and Etchash (OpenCL, CUDA and CPU),
Autolykos v2, FishHash and NexaPoW (GPU; their CPU references verify every GPU
candidate), and RandomX `rx/0` and VerusHash 2.2 (CPU), with native GPU + CPU
dual mining in one process.

The implemented coin integrations are **RVN** and **NEOX** (KawPow), **FIRO**
(FiroPoW), **ETC** (Etchash), **ERG** (Autolykos v2), **IRON** (FishHash),
**XMR** and **ZEPH** (RandomX) and **VRSC** (VerusHash). **NEXA** computes
NexaPoW on the GPU and now speaks the dialect its pools actually use, but no
pool has accepted a share yet (see below), so it has no launcher. The other requested coins are not
implemented, have no reachable pool, or no longer use their historical mining
workflow; their consensus and integration status is in
[COIN_SUPPORT.md](docs/COIN_SUPPORT.md).

Full findings, what was actually tested and on which hardware, and the
remaining limits are in the audit reports (`AUDIT_REPORT_*.md`). Only an AMD
Ryzen 5 5600X and an AMD Radeon RX 6750 XT were available: NVIDIA, Intel GPU
and Intel CPU paths are not hardware tested (CUDA compiles and is statically
reviewed only). Real pools were used where a pool accepts a placeholder login
with no payout address: shares were accepted for ERG (3/3, Kryptex), IRON (2/2,
Kryptex), NEOX (4/4, rplant), ZEPH (3/3, Kryptex) and VRSC (3/3, LuckPool).
NEXA is the exception. Its submit dialect is now settled -- those pools take
five parameters with the whole nonce in positions 2 and 4, not the
specification's four -- so shares reach the pool's proof-of-work validation
instead of being refused for their size. The pool then disagrees with the
proof: six readings of the hashed bytes have been mined and answered, none
accepted, with the share target and the hash function both ruled out
separately. Kryptex answers nothing at all. See `docs/COIN_SUPPORT.md` for what
was tried and what is left. For the remaining coins only the
connection, the handshake and the pool's refusal of the placeholder were
observed. Long runs used the local pool simulator, and the real pool for VRSC.

## Build and inspect

```text
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
build\Release\floppaminer.exe --list-algorithms
build\Release\floppaminer.exe --list-devices
```

TLS defaults to enabled and requires OpenSSL development libraries. On
Windows the binary uses the static CRT, so OpenSSL must be static too: vcpkg's
`x64-windows-static` triplet is picked up automatically, and any other static
OpenSSL tree works with `-DOPENSSL_ROOT_DIR=<tree> -DOPENSSL_USE_STATIC_LIBS=TRUE`
(configure `build_release` that way once; `package_release.ps1` keeps those
cached values). CUDA
requires a compatible Toolkit at build time and an NVIDIA driver at runtime;
KawPow additionally needs the matching NVRTC runtime. RandomX is built from the
vendored reference implementation in `third_party/RandomX` (tevador/RandomX
v1.2.3, see its `FLOPPA_VENDOR.md`); `-DFLOPPA_ENABLE_RANDOMX=OFF` removes it.
`BUILD-INFO.txt` records compiled capabilities. A minimal CPU build can use
`-DFLOPPA_ENABLE_OPENCL=OFF -DFLOPPA_ENABLE_CUDA=OFF`; add
`-DFLOPPA_ENABLE_TLS=OFF` only when deliberately building without TLS. A
no-TLS build rejects encrypted pool URLs; it never downgrades them.

Link-time code generation is on by default for this project's own libraries
(`-DFLOPPA_IPO=OFF` turns it off, and it is skipped automatically on a
toolchain that does not support it). The vendored RandomX library is
deliberately excluded: its hot loop is machine code its own JIT emits at run
time, so there is nothing there for a link-time pass to improve. Measured on
this project's reference machine, alternating A/B: VerusHash +4.2%, NexaPoW and
KawPow unchanged, RandomX unchanged.

`-DFLOPPA_BUILD_TESTS=OFF` removes test hooks and test executables.
`-DFLOPPA_SANITIZER=address` enables MSVC ASan or GCC/Clang ASan+UBSan (test
timeouts are scaled for it); `thread` requires a supported GCC/Clang host.
Hardware tests carry the `needs_gpu` label and the full RandomX dataset test
`needs_large_memory` (about 2.4 GiB): on a machine without them use
`ctest ... -LE "needs_gpu|needs_large_memory"`. Linux TLS/sanitizer CI jobs are
provided; their presence is not a claim that they have been executed.

## Mining

Algorithms added in the 2026-10-21 expansion (`ethash`, `kheavyhash`, `xelishash`, `alephium`) and
what was investigated but not implemented: `docs/ALGORITHM_EXPANSION.md`.

Existing `--algo=kawpow` / `--algo=etchash` commands remain supported.
`--backend=auto|cuda|opencl` selects GPU discovery; auto uses PCI identity to
prefer CUDA for the same physical device. `--device=both` mines one algorithm's
job with CPU and GPU workers using partitioned nonce ranges.

Monero on the CPU:

```text
floppaminer.exe --algo randomx --device cpu --url stratum+ssl://YOUR_POOL:YOUR_PORT --user YOUR_XMR_ADDRESS --pass YOUR_WORKER
```

Two different coins at once, in one process (GPU session + CPU session):

```text
floppaminer.exe --gpu-algo kawpow --gpu-url stratum+ssl://RVN_POOL:PORT --gpu-user YOUR_RVN_ADDRESS.YOUR_WORKER ^
  --cpu-algo randomx --cpu-url stratum+ssl://XMR_POOL:PORT --cpu-url stratum+ssl://XMR_BACKUP:PORT ^
  --cpu-user YOUR_XMR_ADDRESS --cpu-pass YOUR_WORKER
```

Each session has its own pool client, failover list, job, nonce space and
statistics. If one session ends, the other keeps running until Ctrl+C. The CPU
session's threads leave `--cpu-reserve-threads` (default 2) logical CPUs free
and RandomX threads run below normal priority, so the OS, network threads and
GPU feeder threads are scheduled first. Its automatic thread count is also
scaled by the GPU session's intensity (8 threads on a 12-thread CPU at the
default 80, 10 at `--gpu-intensity 100`); `--cpu-threads` sets it directly. See
[configuration options](docs/CONFIGURATION.md) for every flag, bound and JSON key.

## Platforms and architectures

| | x86-64 | ARM64 | x86 (32-bit) |
|---|---|---|---|
| Windows | primary target, GPU and CPU | not built (needs the MSVC ARM64 toolset) | CPU only, interpreter RandomX |
| Linux | `.deb` and `.tar.xz`, GPU and CPU | `.deb`, CPU, OpenCL if a driver exists | CPU only, compiled and tested |
| Android | not shipped | `arm64-v8a`, CPU only | not shipped |

What runs where, how the architecture is detected and exactly what was tested
(and what was not) is in [ARCHITECTURES.md](docs/ARCHITECTURES.md). The Linux
ARM64 instructions, including the Nintendo Switch, are in
[../Linux/README.md](../Linux/README.md).

## CPU backend

`--cpu-mode auto` (default) selects RandomX's full-memory mode (2,336 MiB
dataset and cache, shared by every thread) when `--cpu-memory-limit` (default
4096 MiB) covers it and the free memory of the system, minus a safety margin of
a fifth of the RAM, does too, and light mode (256 MiB) otherwise. Ethash-family CPU
mining stays light unless `full` is requested; its full mode builds one shared
DAG checked against the light reference before use.

RandomX uses the JIT, hardware AES and AVX2 Argon2 only when the library and
CPUID (with the OS saving the matching register state) both report them, and
falls back to the interpreter and software AES otherwise. JIT pages are W^X.
Before mining, three official vectors are replayed with the exact flags, and
the full dataset is checked against the light reference on the current job.
Large pages are attempted and used only if Windows already grants the account
the "Lock pages in memory" right; the miner never changes that right.
`--cpu-affinity physical|all` pins RandomX workers (processor group 0).
`--cpu-tune performance|balanced|efficiency` measures thread counts × affinity
on this CPU once, stores the choice per miner version, CPU and mode in
`%LOCALAPPDATA%\FloppaMiner\cpu-tuning.json`, and reuses it on later runs.
CPU power monitoring and NUMA placement are not implemented, so `efficiency`
means hashrate per thread, not per watt. CPU temperature is read on Linux only
(thermal zones and hwmon in `/sys`, read-only): `--cpu-temp-limit` stops the
miner cleanly at a CPU temperature, by default only on ARM64 systems with 8 or
fewer logical CPUs.

Measured on AMD Ryzen 5 5600X, Windows 11, no large pages, W^X JIT (medians of
3 runs of 10 s after a 3 s warmup): full mode between 2.73 kH/s (6 threads) and
3.28 kH/s (default 8 threads), 3.06 kH/s on all 12 threads; light mode 480 H/s;
dataset initialization 3.8 s. Two series at 8 threads differed by 16 % on this
machine, so these are single-machine figures, not a tuning claim.

## Benchmarks

```text
floppaminer.exe --benchmark randomx --device cpu
floppaminer.exe --benchmark etchash --device cpu --cpu-mode full --cpu-threads auto
floppaminer.exe --benchmark-all --device gpu --backend auto
```

`engine_bench` (built with the test targets, not registered with ctest)
measures one engine without `floppaminer.exe` at all -- useful in a CPU-only
build, in a job that does not build the miner, and for sweeping
`--batch-log2` or `--intensity` without recompiling. It calls the same
benchmark entry points as `--benchmark-only` rather than reimplementing them,
and a thermal watchdog stops a long measurement on a real overtemperature.

Measured on this project's reference machine (AMD RX 6750 XT, Ryzen 5 5600X)
on 2026-09-22, median of 5 runs of 10 s after warmup; raw data and method in
[`docs/session/data/`](docs/session/data/). Autolykos v2, FishHash and NexaPoW
were re-measured on 2026-09-24 after their kernel changes (alternating A/B
against the previous kernels, see
[`docs/session/MATURITY_2026-09-23.md`](docs/session/MATURITY_2026-09-23.md)):

| Engine | Rate | | Engine | Rate |
|---|---|---|---|---|
| Autolykos v2 | 74.62 MH/s | | NexaPoW | 16.07 MH/s |
| Etchash | 41.10 MH/s | | FishHash | 25.25 MH/s |
| KawPow | 27.45 MH/s | | VerusHash (8 threads) | 12.01 MH/s |
| FiroPoW | 26.63 MH/s | | RandomX (8 threads, no large pages) | 3.47 kH/s |

These are kernel throughput on one machine, not valid work delivered to a pool,
and they say nothing about any other GPU or CPU.

Benchmarks run locally without a pool, use a monotonic clock, exclude warmup
and report median, mean and population variance. RandomX warmup is at least
20 s: right after the dataset is built, the first 10 s measured as low as
1.68 kH/s against 3.87 kH/s steady on the test CPU. Tune them with
`--benchmark-runs`, `--benchmark-seconds` and `--benchmark-warmup`.
`--device=both` benchmarks CPU then GPU separately; `--benchmark-all --device
gpu` skips CPU-only engines. No thermally stabilized, power or H/s/W figure is
reported. Persisted automatic tuning exists for RandomX CPU threads and affinity
only (`--cpu-tune`); GPU batch sizes are not tuned automatically. Ethash benchmarks use
synthetic epoch-zero work; current-chain dataset sizes can differ.

## Windows examples

```text
python scripts/generate_examples.py --all
python scripts/generate_examples.py --all --check
```

Eleven generated launchers: RVN and ETC on the GPU, XMR and ZEPH on the CPU,
RVN and ETC on the CPU, and native dual pairs RVN+XMR, ETC+XMR, RVN+ZEPH,
RVN+ETC and ETC+RVN. Each dual launcher starts **one** process with two
sessions. See
[the examples guide](examples/windows/README.md) for placeholders, verified TLS
failovers, pool login conventions, memory budgets and backend selection.
Unsupported combinations are rejected by the generator. The Windows release
package (`package_release.ps1`) does not contain these `.bat` launchers: it
ships the engine and the desktop GUI, and the launchers stay in the source tree
for command-line use.

`--validate-config` checks a command without initializing hardware or
networking. It validates parsed options, not pool acceptance, GPU selection
indices, available memory, compiled TLS support or certificate files.

## Desktop GUI

`floppaminer-gui` is a graphical front end for Windows and Linux (opt-in when
building from source with `FLOPPA_BUILD_GUI`; always in the Windows release
package as `FloppaMiner-GUI.exe`). It starts the unchanged engine with the same
arguments a launcher would use and shows the result, so every `.bat` / `.sh`
launcher and every command line keeps working. Simple mode (coin, wallet, Start) and Advanced mode (every engine
setting), a dashboard with only measured values (`N/A` otherwise), profiles,
logs, hardware detection, a close-while-mining dialog and an update notifier
that never downloads anything.

```text
cmake -S . -B build -DFLOPPA_BUILD_GUI=ON
cmake --build build --config Release --target floppaminer floppaminer_gui
build\Release\floppaminer-gui.exe
```

On Linux: `sh Linux/build_gui.sh`. Details, measured footprint and what is and
is not verified: [the GUI guide](docs/GUI.md).

## Logging for long-running sessions

Direct stdout redirection remains unbounded. The optional wrapper rotates
bounded files, masks passwords known from command/config fields and preserves
the miner's exit status:

```text
python scripts/run_with_log.py --log logs/miner.log --max-bytes 10485760 --backups 3 -- floppaminer.exe --config my-miner.json
```

Files managed with these settings stay within 10 MiB, with three backups;
extra backups left by older settings are not removed automatically. The wrapper
does not recognize arbitrary unknown or transformed secrets and does not add
native log levels. Use an explicit `--config` path when wrapping an executable
found through `PATH`, so the wrapper reads the same password fields as the miner.
