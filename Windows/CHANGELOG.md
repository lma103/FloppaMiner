# Changelog

All notable changes to FloppaMiner are documented in this file.

## [Unreleased] - algorithm expansion

Twenty-two algorithms (four, then the Yespower and Yescrypt families, Scrypt, SHA-256d, SHA-512/256d, Power2b, four Argon2d variants and EvrProgPoW) added after a source review of TeamRedMiner, lolMiner,
SRBMiner-MULTI, XMRig, WildRig and the upstream coin repositories (full matrix,
licences and reasons for what was left out: `docs/ALGORITHM_EXPANSION.md`).
No change to an existing algorithm, kernel, default or CLI behaviour.

- **Audit cycle 4 fixes** (2026-10-29), found by read-only review of the algorithm-expansion commits:
  * SHA-256d CPU sessions (desktop and Android) no longer restart their nonce scan when the pool only changes
    the difficulty on the same work; the restart re-sent shares already accepted, which a pool rejects as duplicates.
  * KawPoW-style Stratum sessions forget their height reference at every new connection; after a reconnection or a
    failover to a pool at a very different height the client ignored every job until the process was restarted.
  * `--cpu-mode auto` caps its memory safety margin at 2 GiB; a fifth of the RAM kept RandomX on light mode
    on a 32 GiB machine with 8 GiB free.
  * EvrProgPoW on the CUDA backend is refused with a clear message (there is no CUDA kernel for it); it used the
    KawPoW padding and failed its start-up self-test. `cuda_sha256d_test` windows were reduced so a correct
    kernel stays under the 64-result cap. The benchmark thermal line says the limit is not enforced while benchmarking.
- **Multi-architecture support: Linux ARM64 and 32-bit x86** (2026-10-26). One source tree, no fork:
  `util/arch.hpp` is the single place that names the architecture, the CMake variable `FLOPPA_TARGET_ARCH`
  (printed as `Target platform` in `BUILD-INFO.txt`) selects the RandomX JIT, and CUDA is built for x86-64 only.
  * **CPU detection** (`cpu_info`): AArch64 features from `getauxval(AT_HWCAP)` (`IsProcessorFeaturePresent` on
    Windows), the core types from `/proc/cpuinfo` (`Cortex-A57 x4`, `Cortex-A55 x4 + Cortex-A76 x4`), big.LITTLE
    classes from `cpu_capacity`, the device-tree model and the memory; `--list-devices` keeps the brand-line
    format the GUI parses. A topology that sysfs does not describe (common on ARM) now still yields one core per CPU.
  * **VerusHash** gets the ARMv8 AES + PMULL path of the Android app, behind function-level target attributes so
    a plain `-march=armv8-a` binary still starts on CPUs without those instructions, and compared with the
    portable code on random inputs before it is used. `implementation_name()` reports the real path.
  * **RandomX**: `HAVE_HWCAP` was never defined for AArch64, so RandomX would have used software AES on every
    ARM64 Linux CPU; it now reads the kernel's AES flag. Other architectures use the interpreter.
  * **Memory and heat**: `--cpu-mode auto` only picks the 2336 MiB RandomX dataset when the free memory minus a fifth
    of the RAM also covers it (a 4 GB handheld stays on light mode); new `--cpu-temp-limit` / `cpu_temp_limit`
    stops the miner cleanly when the hottest CPU sensor in `/sys` reaches the limit, `auto` being 90 C on ARM64
    systems with 8 or fewer logical CPUs and off elsewhere.
  * **32-bit**: the FishHash full dataset (4.6 GiB) is refused instead of failing to compile, and XelisHash and the
    Schnorr code have 128-bit fallbacks that need neither `__int128` nor `_umul128`.
  * **Build and packages**: `Linux/build_arm64.sh` (native or cross), `Linux/toolchains/{aarch64,i386}-linux-gnu.cmake`,
    `Linux/scripts/setup_build_chroot.sh` (Ubuntu 22.04 baseline, glibc 2.35); `package_deb.sh` and
    `package_universal.sh` read the architecture from the ELF header (`floppaminer_0.2.0-1_arm64.deb`).
  * **Tests**: `cpu_arch_test` (48 checks: hwcap words, real `/proc/cpuinfo` samples, `/proc/meminfo`, memory
    ceiling, description), `cpu_thermal_test` (45), `--cpu-temp-limit` parsing in `cli_sessions_test`.
  * **Results** (details and limits in `docs/ARCHITECTURES.md`): Linux x86-64 80/80; Linux ARM64 cross-built with GCC 11.4
    against glibc 2.35 and run under qemu-user (every test passes, the ARM crypto paths included, RandomX AArch64
    JIT vectors included); Linux x86 32-bit compiled and run; Windows x86 compiled and run with two known gaps
    (`pow_protocol_test` aborts in the MSVC x86 Release build only, one test executable is removed by the
    antivirus). **No ARM64 hardware ran the Linux build and nothing was benchmarked on ARM.**

- **`sha256` on the GPU and a fast CPU path** (Bitcoin SHA-256d, 2026-10-25). The CPU session now
  scans nonces with the midstate of the first 64 header bytes and, when the CPU has the SHA
  extensions (cpuid-detected, runtime dispatch, portable fallback), four interleaved SHA-NI lanes
  (`sha256d_scan`); the 8-thread Ryzen 5 5600X went from 71.4 to about 121 MH/s. New OpenCL kernel
  (`sha256d_opencl`, first hash with the nonce word substituted, second hash cut after round 61 as
  a cheap filter, exact 256-bit compare only on candidates) and a CUDA kernel (`sha256d_search.cu`).
  The pool job now carries a `header_source` and the 64-bit nonce is `(extranonce2 << 32) | nonce`,
  so fast backends roll extranonce2 instead of exhausting the 32-bit nonce space; `sha256` becomes
  a CPU and GPU algorithm (`--device cpu|gpu|both`; `both` runs two sessions, one per device), and
  BTC is added to the example launchers (`mine_btc.bat`, `mine_btc_cpu.bat`) and the GUI catalog.
  Tests: `sha256d_scan_test` (40 checks: scalar, SHA-NI and hashlib vectors, genesis header),
  `btc_stratum_test` (78), `opencl_sha256d_test` (24 checks on gfx1031: GPU hashes equal the CPU
  ones and the genesis nonce is the only winner of a difficulty-1 search). AMD gfx1031: 2.39 GH/s
  at intensity 100 (1.93 GH/s at the default 80). Live zpool (placeholder login): CPU 1 of 1 share
  accepted (`d=1`), AMD OpenCL 1 of 1 accepted (`d=16`). **CUDA was compiled for sm_86 only (40
  registers, no spill); it was not run on an NVIDIA GPU and is not validated.**
- **SHA-256d in the Android app** (2026-10-26, CPU). The shared scanner `sha256d_scan` gains an ARMv8 SHA2
  path (two interleaved lanes, picked with `getauxval(AT_HWCAP)` on Linux and Android and
  `IsProcessorFeaturePresent` on Windows ARM64) next to SHA-NI; the API is now hardware-neutral
  (`sha256d_hardware_available`, `sha256d_scan_hardware`, `sha256d_set_hardware_allowed`).
  `sha256d_arm_shim_test` (151 checks) compiles that ARM path on any host against a shim of the four SHA2
  intrinsics and compares it with the portable scan. The Android app got a Bitcoin Stratum client and a
  SHA-256d session copied from these files (`Android 10+/ORIGIN_MAP.md`), a BTC coin whose address is
  checked completely (Base58Check, Bech32, Bech32m) and a `bitcoin:` QR scheme. Host `btc_test` 36/36,
  JVM tests 63/63, whole app on the emulator against a Python pool: 34 shares, all valid. **Not run on an
  ARM CPU with SHA2 and not against a real pool from Android.**

- **`ethash`**: original Ethash (30,000-block epochs, seed epoch equal to the size
  epoch) for ETHW, OctaSpace and other unmodified Ethash chains. It reuses the
  Etchash search kernel, DAG build and EthereumStratum client; only the epoch
  rules differ. `ethash_test` (67 checks: seven reference vectors from
  chfast/ethash, cache and dataset sizes up to the current ETHW epochs, cache
  digests, seed resolution), `opencl_ethash_test` (10 checks on gfx1031, GPU mix
  hash equal to the published vector). Real pool: Kryptex ETHW accepted 1 of 1
  shares at height 25,304,496 (epoch 843) from a placeholder login.
- **`kheavyhash`** (alias `kaspa`): kHeavyHash for Kaspa, AMD OpenCL, with a CPU
  reference that re-checks every GPU candidate and a Kaspa stratum client
  (`kaspa_client`, `kaspa_protocol`). `kheavyhash_test` (30 checks against the
  rusty-kaspa vectors and an independent cSHAKE256 path), `kaspa_test` (56 checks,
  scripted pool), `opencl_kheavyhash_test` (22 checks, GPU hashes equal the CPU
  byte for byte). Pool stage: the first five Kryptex shares (minimum difficulty 512, about
  2.2e12 hashes each) were all **rejected** with `[-1,"Invalid share"]` although the CPU
  re-check passed. The PoW code matches rusty-kaspa line by line; the one difference found
  against the `kaspa-miner` stratum client is the submitted nonce: it sends the whole 64-bit
  nonce as 16 digits, this miner sent only the 12 after the extranonce. The miner now sends
  the whole nonce and, until a form is confirmed, resends one rejected share in the other form
  (`kaspa_test` 67 checks). Not yet confirmed by a pool verdict. CUDA: not built.
- **`alephium`** (alias `alph`): Alephium Blake3 on AMD OpenCL with a CPU reference
  that re-checks every GPU candidate, and a client for the JSON stratum Kryptex
  uses (`alephium_client`, `alephium_protocol`; per-chain object jobs, extranonce,
  submit object with the 24-byte nonce). `PowJob` gains `chain_from`/`chain_to`
  (default 0, no effect on other algorithms). `alephium_test` (73 checks, hash
  vectors from an independent BLAKE3), `opencl_alephium_test` (25 checks, GPU
  hashes equal the CPU for one to sixteen BLAKE3 blocks). Live pool: handshake,
  jobs and the kernel self-check work on Kryptex ALPH and **2 of 2 real shares were accepted**
  (about 12 hours at 240 to 300 MH/s), which confirms the submit object and the chain filter. CUDA: not built.
- **`xelishash`** (alias `xelis`): XelisHash v3 on the CPU, with a Xelis stratum
  client and a CPU session. New shared pieces: a multi-chunk BLAKE3 tree hash
  (`blake3_hash`, checked against 25 official vectors up to 102,400 bytes) and a
  portable ChaCha implementation. `xelishash_test` (35 checks, both reference
  vectors of xelis-project/xelis-hash), `xelis_test` (46 checks, including a CPU
  session whose three shares are re-verified by the scripted pool from its own copy
  of the 112-byte work).
- **`yespower`, `yespowerr16`, `yespowerr8`**: Yespower 1.0 on the CPU (N=2048 r=32,
  N=4096 r=16, N=2048 r=8), ported from the Openwall reference (BSD-2-Clause), with
  the project's first Bitcoin-style Stratum v1 client (`btc_stratum_client`,
  `btc_stratum_protocol`: coinbase and extranonce2, merkle branches, word-swapped previous hash,
  scrypt-like difficulty with 16 extra bits) and a CPU session (`btc_cpu_session`).
  `PowJob` gains `extra_hex` (the extranonce2 text; empty for every other algorithm).
  `yespower_test` (27 checks, Openwall vectors), `btc_stratum_test` (50 checks,
  header equal to an independent Python assembly of a real zpool job, scripted pool,
  CPU session shares re-verified by the pool). Real pool, zpool placeholder login:
  `yespower` 1/1 accepted (port 6234), `yespowerr16` 2/2 accepted (port 6534). Live runs
  also showed that a yiimp-style pool refuses hashes without 16 zero bits whatever the
  announced difficulty (the client floors the target at 2^240) and that the zpool
  `yespower` port is r=32; `yespowerr8` (Openwall's own parameter set) is accepted on the
  Tidecoin port (3/3).
- **`yescrypt`, `yescryptr8`, `yescryptr16`, `yescryptr32`**: the legacy Yescrypt 0.5
  family, which is Yespower 0.5 in the same engine (N=2048 r=8 with the header as
  personalization; "Client Key" at N=2048 r=8 and N=4096 r=16; "WaviBanana" at N=4096 r=32).
  Self-tests use the exact Openwall vectors; `btc_stratum_test` now has 57 checks and runs
  the CPU session against the scripted pool for three variants. Real pool, zpool placeholder
  login: `yescrypt` 1/1 accepted, `yescryptr8` 3/3, `yescryptr16` 2/2, `yescryptr32` 1/1.
- **`yespowersugar`, `yespowerurx`**: Yespower 1.0 N=2048 r=32 with the Sugarchain and
  "UraniumX" personalizations (parameters from the cpuminer-opt README). Live zpool:
  `yespowersugar` 2/2 accepted, `yespowerurx` 1/1. The `yespower` self-test now uses its own
  exact Openwall vector (N=2048 r=32). The remaining zpool yespower coins (SMT, MGPC, ADVC,
  EQPAY) are not implemented: their parameters were not found in a primary source.
- **`scrypt`**: Scrypt N=1024 r=1 p=1 on the 80-byte header, on the same Bitcoin-style client
  and CPU session. `scrypt_test` (20 checks: RFC 7914 vectors and three headers, all equal to
  OpenSSL's scrypt), `btc_stratum_test` (60 checks, includes a scripted-pool session for
  scrypt). The single-iteration PBKDF2 now lives in `sha256.cpp`. Live zpool (placeholder
  login, password `c=BTC,d=1` to lower the start difficulty from 16384 to 8): 2/2 accepted.
- **`sha256`** (alias `sha256d`) and **`sha512256d`** (Radiant-style): double SHA-256 and
  double SHA-512/256 of the 80-byte header on the same client and session; the per-algorithm
  table in `btc_cpu_session` now also carries the hash kind and the difficulty-1 extra bits
  (0 here, 16 for scrypt-like algorithms). New `sha512.*` (constants computed from first
  principles, `sha512_test` 40 checks against OpenSSL and FIPS 180-4), `btc_stratum_test` 68
  checks. Live zpool (placeholder login, `d=0.05`): `sha256` 3/3 accepted, `sha512256d` 1 accepted.
- **`power2b`**: Yespower 1.0 with BLAKE2b in place of SHA-256 (N=2048, r=32, key
  "Now I am become Death, the destroyer of worlds"). `YespowerParams` gains a `blake2b` flag;
  `yespower_test` (30 checks) reproduces the vector of an independent yespower binding.
  Live zpool: 1/1 accepted.
- **`argon2d500`, `argon2d1000`, `argon2d4096`, `argon2d16000`**: Argon2d (versions 1.0 and 1.3,
  multi-lane) over the 80-byte header, new `argon2d.*` on the project's BLAKE2b.
  `argon2d_test` (24 checks: RFC 9106 vector and vectors from an independent Python
  implementation), `btc_stratum_test` 74 checks. Live zpool (placeholder login): 500 3/3,
  1000 2/2, 4096 2/2, 16000 1/1 accepted.
- **`evrprogpow`** (aliases `evr`, `evrmore`): Evrmore EvrProgPoW on the KawPoW code and OpenCL
  kernel, with the "EVRMORE-PROGPOW" padding (a build define in the kernel, a pointer in the
  CPU variant table) and 12,000-block epochs. `evrprogpow_test` (11 checks),
  `opencl_evrprogpow_test` (13 checks, GPU equals CPU). Live zpool: shares were accepted
  (6 of 136 in the first run) but most were rejected with "Invalid share". A logging proxy
  showed this is zpool's validation: held shares forwarded right after the next block's job
  were accepted 12 of 12, while the same miner's first KawPoW share on Kryptex's Ravencoin
  pool was accepted. CUDA is not extended.
- **Not changed:** the GUI catalog and the example launchers do not list the new
  algorithms yet (no pool endpoint was share-tested for them in this pass beyond
  the results above). No benchmark was run for these algorithms on purpose.
- Environment: on this machine the antivirus removed `cli_fuzz_test.exe` and
  `cli_sessions_test.exe` from the test build folder right after linking (the
  same effect as the earlier Defender/Bitdefender notes); both pass when linked
  into another folder (59/59 and 4142/4142).

## [Unreleased] - desktop GUI

- **Desktop GUI for Windows and Linux (`floppaminer-gui`).** A separate FLTK 1.4.5
  program (vendored in `third_party/FLTK`, static, opt-in with
  `-DFLOPPA_BUILD_GUI=ON`) that starts the unchanged engine with a structured
  argument list. Simple (one page like the Android app: mode, a coin block per
  device with its own wallet and intensity, Start greyed out until valid) and
  Advanced modes over one configuration, a Tester that benchmarks the CPU and GPU
  and ranks the results by estimated earnings in US dollars per day (public
  WhatToMine, moneroblocks.info and CoinGecko data, on request; GPU, CPU or both), a separate CPU intensity for dual mining, automatic DPI scaling with the window clamped to the screen, home page,
  hardware detection from `--list-algorithms` / `--list-devices`, profiles, logs,
  settings, close-while-mining dialog (Stop Mining & Exit / Continue in
  Background / Cancel), notification-area icon on Windows, an update notifier
  with no feed and no automatic download. No engine, kernel, default, Android or
  shared-code change; launchers and command lines are unaffected. Guide:
  `docs/GUI.md`. Tests: `gui_core_test` (212 checks), `gui_controller_test` (45,
  scripted engine), `gui_tester_test` (83), `gui_engine_args_test` (59, real `--validate-config`),
  `gui_tray_test` (18, Windows), `gui_catalog_test`. `package_release.ps1
  -WithGui` and `Linux/build_gui.sh` build and package it. GUI footprint measured
  here: 23.9 MiB working set / 0.10 % of a core idle on Windows, 16.9 MiB on
  Linux under Xvfb. Real mining through the GUI and the Linux container
  packaging were not exercised.

## [Unreleased] - part 12 (audit cycle 3, protocol v1.1)

Static findings from three read-only audits, fixed with a test each. The new
Linux GUI tests and the Android job-switch test were also run against the sources
before the fixes and fail there. No engine, kernel or default change. Run on
Windows (MSVC, `ctest`), WSL2 Ubuntu (GCC 15.2, `ctest`), Gradle (JVM tests,
lint) and the Android host tests. Nothing was run on NVIDIA, on the tablet or on a
real pool, and the GUI was not used to mine for real.

- **Windows release package: the GUI is included and there are no `.bat`
  launchers.** `package_release.ps1` now builds and packages `FloppaMiner-GUI.exe`
  (with `GUI.md` and the FLTK license) by default; `-NoGui` leaves it out and the
  old `-WithGui` is still accepted and does nothing. The `launch_*.bat` files, the
  `mine_*.bat` examples and `EXAMPLES.md` are no longer copied into the package;
  they stay in the source tree, and the no-TLS rename no longer rewrites
  launchers. The Linux `.deb` and `.tar.xz` packages are unchanged and do not
  contain the GUI.
- **GUI: a graphics-card listing that times out or fails is no longer reported as
  "no graphics card".** The page now says the listing did not finish (or shows the
  engine's error) and offers Redetect; the starting configuration is no longer
  switched to Monero on the CPU in that case.
- **GUI Tester: it now uses the user's own settings.** The device selection,
  temperature limits, CPU memory limit and reserved threads are passed to the
  benchmark; before, every card was tested at 100 % with the engine's default
  limits.
- **GUI: saved solo URLs keep their credentials only when "save password" is on**
  (the credentials end at the last `@` before the first `/`, as in the engine, so a
  password with `?`, `#` or `@` is covered; the masked command shown in the log
  uses the same rule). Settings, profiles and the working configuration written by
  the GUI on Linux are now private (0600, new folders 0700); its log file is not.
- **GUI: the update-source rule "https, or loopback" compares the exact host and
  refuses any `@`** (`http://localhost@host/`, `http://localhost?@host/` and
  `http://localhost.host/` are refused).
- **GUI: settings, profiles and the working configuration are never deleted by a
  failed replace**; the replace is retried and the previous file is kept. On Linux
  an error from `fsync` or `close` (full disk, quota) also leaves the previous file
  in place.
- **GUI, Windows: the notification-area icon comes back after Explorer restarts**
  (top-level hidden window that receives `TaskbarCreated`; whether the icon is
  wanted is kept apart from whether the shell has it, so a failed add is retried at
  the next tick and `hide()` is final). Tested by deleting the icon and sending
  `TaskbarCreated` directly; a real Explorer restart was not done. The GUI
  restricts DLL loading to System32.
- **GUI, Linux: the engine path is made absolute before the working directory
  changes (a relative `FLOPPA_MINER_PATH` gave exit code 127), the engine
  inherits no extra file descriptors, `Linux/build_gui.sh test` builds
  `gui_tester_test`.** An exception in the output callback no longer ends the GUI.
- **Android: a new RandomX job is looked for before every hash.** Every 32 hashes
  meant up to 0.8 s with the JIT (more with the interpreter) of shares for a
  finished job. Host `session_test job_switch`: 60 and 59 late shares before, 2
  and 2 after.
- **Android: the death of the capability-probe process is no longer taken for an
  illegal instruction.** A native crash on SIGILL, SIGTRAP, SIGABRT, SIGBUS or
  SIGSEGV is final; a kill by the system is not cached; when Android cannot say
  (API 29), the probe is repeated once.
- **Tests:** the Android host `vectors_test` now includes `<stdexcept>` (it did not
  compile with GCC 15).

## [Unreleased] - part 11 (audit cycle 2, protocol V2)

- **RandomX hashes with the library's pipelined API.** The mining loop and the
  benchmark finish one hash and fill the scratchpad of the next in a single
  pass (`randomx_calculate_hash_first/next`) instead of one call per nonce.
  Ryzen 7 4800H, 8 threads, full mode, W^X on, 5 x 10 s after a 20 s warmup,
  ABBA twice: 1.785 kH/s before (medians 1.79, 1.78, 1.79, 1.78), 1.870 kH/s
  after (1.86, 1.87, 1.88, 1.87), +4.8%. The upstream `randomx-benchmark
  --secure` shows +4.2% for the same switch. The Android session still hashes
  one nonce at a time.

- **Linux: `--cpu-affinity physical` no longer packs the first threads into one
  L3 domain.** On the Ryzen 7 4800H (two CCX with 4 MiB of L3 each) four
  `physical` threads landed in a single CCX and measured 1.21 kH/s; they now
  alternate between CCX (1.72 kH/s) like four threads pinned by hand to one core
  of each CCX (1.69 kH/s). The L3 domain comes from sysfs; Windows keeps the
  previous order until it fills the domain.

- **`--cpu-tune` also measures the default thread count and a count derived
  from the L3 size** (total L3 / 2 MiB, one scratchpad per thread), which the
  candidate set missed (6c/12t: {6, 9, 10, 12} without the default 8). The
  default thread count itself is unchanged.

- **Solo ETC mining pauses while the node gives no work.** It was the only work
  source without the pause added for pool sessions in part 10: with the node
  down or resyncing the GPUs kept hashing a stale block template.

- **Android: the 5% battery floor of part 10 ignores a missing battery and a
  0% reading while charging**, which TV boxes and boards without a battery can
  report. A start at exactly 0% on a charger is no longer refused; 1 to 5%
  still is, and 0% off the charger still is. Kotlin, not compiled here.

- Tests: the check that a short reconnect stays inside the grace period passed
  whatever the reconnect lasted and is removed; the concurrency check of the
  link gate now also checks the state afterwards; the failback scenario covers
  `connected()` of the VerusHash client.

- Measured, not changed (Ryzen 7 4800H, shipped binary of part 10, full mode,
  W^X on, THP `always`, no reserved huge pages, 5 x 10 s after a 20 s warmup):
  1.69 kH/s at 4 threads, 1.74 at 6, 1.72-1.83 at 8, 1.63 at 12, 1.55 at 14,
  1.65-1.68 for the automatic 11 threads (+7.6% for 8 threads over the
  automatic count in four ABBA pairs); light mode 532 H/s. RandomX needs 2 MiB
  of L3 per thread and this CPU has 2 x 4 MiB, so the rate stops growing at 4
  to 8 threads. The kernel's TLB-shootdown interrupt counter rises from about
  82,000/s at 4 threads to about 315,000/s at 16 threads, i.e. about 16 x
  (threads - 1) per hash, the cost of the 16 `mprotect` calls per hash that
  W^X needs; what those interrupts cost in hashrate was not measured (it needs
  a binary without W^X, which is a decision for the project owner).

## [Unreleased] - part 10 (audit cycle 1, protocol V2)

- **Desktop sessions pause while no pool is connected.** Without a login
  the CPU workers and GPU dispatchers kept hashing at full power on the last
  job and every share they found was refused locally. They now pause once the
  pool has been gone for 5 s (short drops such as a failback probe never pause
  anything) and resume as soon as the client has logged in again; each
  transition is logged once. Android already behaved this way. Measured
  locally against a fake VerusHash pool that drops and returns (2 threads):
  2.00 CPU cores before the drop and during the 5 s grace, 0.00 while the pool
  is gone, 2.00 again about 4 s after it returns; the previous build stays at
  2.00 cores. The KawPow CPU path shows the same (2.00 / 0.00 / 2.00 cores).
  The GPU dispatchers keep beating their stall-monitor heartbeat while paused.
  No measurable hashrate difference while the pool is connected (three ABAB
  pairs against the previous commit, fake pool, 2 threads): VerusHash
  2.93-2.97 MH/s before and 2.90-2.97 MH/s after, RandomX light mode 144.7 H/s
  on both sides (15 readings each). The first version of the check read the
  clock on every call, which costs about 1 us on a machine whose clock source
  is HPET and lowered the VerusHash rate by 2.4-2.6%; the final version reads
  it only while the link is down.

- **VerusHash candidates are verified with the portable code on the
  desktop, and the session stops after 3 disagreements.** The desktop checked
  each candidate with the same AES-NI/PCLMULQDQ path as the hasher, so a
  broken fast path dropped every share silently. Android already used the
  portable verifier; it now also names the worker's error in the end reason.

- **Autolykos and FishHash table/dataset builds are watched for GPU stalls.**
  The stall monitor of 9275941/bc893fe did not cover them, although they are
  chains of driver calls and Autolykos rebuilds its table at every block
  height. A driver hang there froze the process instead of ending it with exit
  code 3.

- **PoW GPU thermal protection matches KawPow/Etchash:** temperatures are
  polled every 3 s (they were evaluated every 10 s), the PoW benchmarks stop at
  the temperature limit, and a device stopped for being too hot ends the session
  with exit code 1 instead of 0. Tested on the Radeon Vega 7 (rusticl): a
  NexaPoW benchmark with `--temp-limit 30` stops with "GPU temperature limit
  reached during benchmark".

- **CUDA devices older than the oldest compiled kernel are no longer used.**
  The kernels are built for sm_75 and newer, but a Pascal board was listed and
  preferred over its OpenCL twin, then failed with "no kernel image is
  available". It is skipped for CUDA and `--backend auto` keeps its OpenCL
  device; `--list-devices` prints a note. COMPILES and unit-tested; no Pascal
  hardware was available.

- **Linux: SIGHUP (closed terminal, dropped SSH session) now stops the miner
  cleanly** instead of killing it (exit 129). It is left alone when it is
  already ignored, so `nohup floppaminer ...` still survives a closed terminal.

- **`stratum+tls://` is accepted as a synonym of `stratum+ssl://`** on the
  command line and in `config.json` (the Android app already did).

- **Android: the battery stops mining at 5% or less even while Android reports
  "charging"** (and refuses to start there). A weak charger can report
  "charging" while the battery keeps draining under the load. Kotlin, not
  compiled on the build host.

- Documentation: the Linux README names the right `.deb` file, no longer
  claims the CPU priority is lowered in dual mode only, and lists what was
  tested; the three root launchers that take a wallet refuse to start with the
  `YOUR_*` placeholders; the no-TLS packaging warning no longer names a
  launcher that does not exist; the Android README says that a sleeping device
  does not retry the pool by itself; `ORIGIN_MAP.md` lists the copies that
  differ from the desktop.

## [Unreleased] - part 9 (total audit)

- **KawPow/Etchash/FiroPoW at intensity 100: the GPU batch adapts toward 80 ms.**
  The configured batch (`-DFLOPPA_GPU_MAX_BATCH_LOG2`, default 2^20) is now a
  floor; a card that finishes it faster grows it, at most doubling per batch,
  up to four times the floor. A card slower than 80 ms per batch keeps exactly
  the old behaviour, so the job-switch latency and Windows GPU-watchdog margin
  that ruled out a larger fixed batch are unchanged where they mattered.
  KawPow on the RX 6750 XT (`gfx1031`), `--benchmark`, epoch 0, 5 x 60 s per
  run, B/A/B: 27.92 / 27.73 / 27.92 MH/s (+0.70%); the same batch in
  `engine_bench` at epoch 520 (5184 MiB DAG), A/B/A: 25.79 / 25.94 / 25.79 MH/s
  (+0.59%). Etchash, `--benchmark`, B/A: 42.30 / 41.91 MH/s (+0.93%). FiroPoW
  and CUDA are not measured. `gpu_batch_policy_test` covers slow, fast and very
  fast cards.

- **Fixed: solo mining could lose a found block.** The node RPC client kept
  using its connection after a reply with `Connection: close` (or an HTTP/1.0
  reply without keep-alive). `eth_submitWork` is never replayed, so the
  solution was sent on a closed socket. The client now reconnects before the
  next call.

- **Fixed: the NexaPoW GPU self-check retired a healthy GPU about once in
  5,000 sessions**, when none of its 64 probe nonces met the 1/8 probe target.
  The probe target is now 1/4 (1e-8).

- **Fixed: a damaged CPU-tuning cache file with 64 entries made storing a
  tuning result throw.**

- **Fixed: a build without TLS accepted a session whose pools are all
  `stratum+ssl://`** (`--validate-config` said valid, mining could only fail at
  connect time). Such a session is now refused at startup; a session that mixes
  TLS and plain pools gets a warning.

- `engine_bench`: the Ethash-family bench now runs the thermal watchdog, and
  `--epoch N` benches a real-size DAG.

## [Unreleased] - part 8 (maturity pass)

- **FishHash on the GPU: +118%** (11.58 → 25.25 MH/s on an RX 6750 XT,
  `gfx1031`, alternating A/B). The ISA showed the 24 16-byte reads of each
  round serialized, each one followed by a wait for its completion; they now
  go out in one burst (`__builtin_amdgcn_sched_barrier`, under
  `__has_builtin`, no effect outside AMD).

- **Autolykos v2 on the GPU: +12.2%** (66.48 → 74.62 MH/s, alternating A/B).
  Same defect on the 32 table elements; reads now go in bursts of 8 elements.

- **NexaPoW on the GPU: +16.7%** (13.77 → 16.07 MH/s, alternating A/B).
  SHA-256, HMAC and RFC 6979 work on 32-bit words instead of byte arrays
  indexed at run time: scratch memory 1,984 → 384 bytes per work-item.

- The CUDA kernels of these three engines are not modified: they could never
  run here (no NVIDIA GPU), and a port that cannot be run would be a guess,
  not an optimization.

- **Fixed: Iron Fish refused a valid handshake.** A pool answering
  `"error": null` (the ordinary JSON-RPC form of a success) was treated as an
  error, because only the presence of the key was tested. Only an `error`
  object now counts as a refusal; `pow_client_test` covers the `null` form.

- **Fixed: a job that only changes its identifier restarted RandomX and
  VerusHash at the beginning of the nonce space.** The cursor was reset as
  soon as the identifier changed, while the blob, seed, header and extranonce
  were identical: the same nonces were hashed again, and a share found twice
  was sent twice. `cryptonote_same_nonce_space` and `verus_same_nonce_space`
  separate "same work" from "same nonce space"; the protocol tests cover both
  cases.

- **Fixed: concurrent ADL telemetry requests.** Two GPU sessions could query
  ADL at the same time from two threads; the calls are now serialized.

- **`kernel_info`** (a tool, not in ctest) compiles each OpenCL kernel and
  prints VGPRs, SGPRs, spills, private (scratch) and local memory, as the
  driver produced them.

- **`pool_failover_chain_test`**: a chain of three pools with a round trip
  (pool 1 missing → 2 → 3, back to 1, then wrap-around to 3), each pool with
  its own extranonce and target, for four client families (EthereumStratum,
  CryptoNote, Verus, Ergo): 20/20.

- **NEXA: four new readings, still refused.** Whole nonce reversed,
  little-endian counter, a 12-byte preimage `extranonce1 || extranonce1 ||
  counter`, and the nonce as sent but submitted only at 32x the target or
  more: 53 shares answered on `stratum-eu.rplant.xyz:7092`, none accepted
  (`[23,"bad share "]`, best at 366x the target, all re-verified above the
  target by the CPU). The remaining hypothesis is the address: rplant switches
  the placeholder address to its "donate pool". NEXA stays **NOT pool
  validated**.

- **Docs:** in dual mining, the GPU intensity also sets the automatic CPU
  thread count; `--cpu-threads` decouples the two.

## [Unreleased] - part 7 (measurement, CI, campaigns)

- **This repository's Windows CI job was red, silently.**
  `cpu_backend_test` asserted that NexaPoW advertises `"OpenCL/CUDA"` whatever
  the configuration. The string is `"OpenCL"` as soon as CUDA is not built, so
  every build without CUDA failed — and that is exactly what this job
  configures (`-DFLOPPA_ENABLE_CUDA=OFF`) before running that test. The test
  now compares what is advertised with what was built, which requires
  `FLOPPA_BUILT_OPENCL` and `FLOPPA_BUILT_CUDA` to be public. Checked both
  ways: passes with CUDA and without.

- **`engine_bench`** measures an engine's throughput without
  `floppaminer.exe`. Autolykos v2, FishHash, NexaPoW, RandomX and VerusHash go
  through the benchmark entry points that already live in the libraries, the
  very ones `--benchmark-only` calls; only the Ethash family, whose loop lives
  in `main.cpp`, is reproduced. An independent thermal watchdog samples the
  card on its own thread and stops the measurement on a real overrun; past
  fifteen minutes of cumulative load, missing telemetry becomes a refusal to
  start rather than a warning. `--batch-log2` and `--intensity` expose the two
  settings that had never been measured.

- **`nexa_pool_live_test`** answers the one question no offline test can
  settle: what a real pool does with the share this miner sends. It drives
  the production client, kernel and verifier, mines several readings of the
  preimage on disjoint slices of the nonce space, and separates the verdicts
  per arm.

- **The fuzzing budget becomes a campaign parameter.** `FLOPPA_FUZZ_SCALE`
  multiplies the iteration counters without recompiling, so that the long
  campaign and the non-regression guard are the same binary. When unset, each
  target keeps its original value. An invalid value is reported, then ignored
  rather than treated as 1.

- **The Stratum fuzzer's timeout followed the clock, not the work.**
  `wait_for_job_id` armed 30 s at connection time; at 400,000 lines the server
  is still writing when that timeout expires, and the test then blamed the
  client for being stuck. The grace period now starts when the last byte is
  on the wire. Checked up to 2,000,000 hostile lines.

- **CI builds the production configuration** (`FLOPPA_BUILD_TESTS=OFF`),
  which no job built — the one that had already been broken without anyone
  noticing — and runs a **weekly fuzzing campaign** at `FLOPPA_FUZZ_SCALE=50`.

## [Unreleased] - part 6 (Nexa pool dialect)

- **Nexa shares are no longer refused by pools that announce a height.** Two
  earlier phases tried four nonce encodings against rplant and Kryptex and got
  the same `[20,"incorrect size of nonce"]` every time, which the Echelon
  specification does not explain. The specification is not what those pools
  speak: they run the node-stratum-pool family, whose `mining.submit` takes
  five parameters and whose share handler overwrites the submitted nonce with
  `extranonce1 + extranonce2`. Sending the Echelon four-parameter form makes it
  read the whole nonce as an extranonce2, concatenate its own extranonce1 in
  front, and reject the 24-character result for not being 16.
  What those pools accept, established by probing one live pool rather than by
  guessing: `[worker, job_id, nonce, ntime, nonce]`, the whole nonce in both
  parameter 2 (validated against the pool's extranonce1 prefix) and parameter 4
  (validated to be nonce_size bytes). Parameter 3, the time, is filled with the
  placeholder the Ergo path already uses: `undefined`, an empty string, zeros
  and a real timestamp all get past the pool's *parsing*, which is as far as
  that probe could see. Whether the pool then uses the value is a separate
  question and an open one -- see below.
  The Echelon four-parameter form is unchanged for pools whose notify carries
  nbits and a time, and the two dialects are told apart exactly as the notify
  parser already tells them apart.

  **This does not make NEXA a mined coin.** Shares now reach the pool's
  proof-of-work validation instead of being refused for their size, and the
  pool answers `[23,"bad share"]`: it disagrees with the proof, which means
  the bytes it hashes are still not the bytes this miner hashes. Six readings
  of those bytes have been mined against `stratum-eu.rplant.xyz:7092` and
  answered, 20 shares in total, none accepted:

  | Reading | Shares | Verdict |
  |---|---|---|
  | commitment reversed (Echelon), 8-byte nonce | 7 | rejected |
  | commitment as sent by the pool, 8-byte nonce | 7 | rejected |
  | 16-byte nonce, the 8 wire bytes left-padded | 3 | rejected |
  | 16-byte nonce, extranonce and counter as two big-endian 64-bit halves | 5 | rejected |
  | 12-byte nonce, left-padded | 2 | rejected |
  | time field: zeros, unix 32-bit, unix 64-bit (8-byte nonce) | 6 | rejected |
  | **total** | **30** | **0 accepted** |

  Two further explanations were ruled out without mining for them. The share
  target is right: the same notify carries nbits `1b00ef05`, which against
  this project's difficulty-1 constant puts the network difficulty near
  70,000, and Nexa's published figures at the time (54.6 K, ~2 TH/s) agree --
  a wrong constant would be off by orders of magnitude. And the hash itself is
  right: it reproduces both of the specification's worked examples, and the
  node's own `GetMiningHash` is `headerCommitment` then the nonce vector with
  its compact-size prefix, which is what `nexapow_hash` computes.

  The time was the last technical hypothesis and it is now eliminated. Nexa's
  header commitment covers `nTime`, so a pool that lets miners roll the time
  would have to recompute the commitment from the submitted value, and the
  placeholder would then produce a nonsense header. Four values were mined --
  the placeholder, zeros, the current time in 8 hex digits and in 16 -- and
  all four were rejected.

  What is left is the login. rplant answers this project's
  placeholder address with `!!! Wrong wallet address, switch to donate pool !!!`
  and, after a run of rejected shares, sends
  `client.reconnect ["127.0.0.1","445",5]` -- a redirect to the local SMB port,
  which this client ignores because it implements no `client.reconnect` at all.
  Whether a valid address changes the verdict is untested: this project mines
  with placeholder addresses only.

  `nexa_pool_live_test` (not registered with ctest -- it needs the internet, a
  pool and a GPU) is how any of this is re-checked, and how a new reading is
  added: one entry in its arm table, one run.

## [Unreleased] - part 4 (consolidation, optimization, long runs)

- **NexaPoW on the GPU is 3.2x faster.** Three measured steps on AMD `gfx1031`
  (5 runs of 10 s after a 3 s warmup): a dedicated squaring, one field
  inversion for both points (Montgomery's trick) and a binary Jacobi symbol
  instead of an exponentiation chain took 3.07 to 4.30 MH/s; a fixed-base table
  with 16-bit windows (16 mixed additions instead of 32, 63 MiB built once per
  process in 0.21 s) took it to 6.34; porting libsecp256k1's 10 x 26-bit field
  arithmetic, whose products are native 32 x 32-bit GPU multiplies, to 9.71
  MH/s. Stage-by-stage parity with the CPU reference (14/14) after each step.
  Efficiency went from 0.078 to 0.098 MH/s per watt.
- **FishHash is 4.6% faster** (7.77 to 8.13 MH/s): the 96 modulo operations per
  hash use an exact reciprocal multiply, which the AMD OpenCL compiler did not
  generate. An attempt at fusing the round's loops was measured at -0.5% and
  dropped; the same reciprocal applied to the dataset build and to Autolykos's
  per-nonce modulo measured no gain and was dropped too.
- **CUDA kernels for NexaPoW** (`nexapow_search.cu`), a line-for-line port of
  the OpenCL kernels, compiled by nvcc for Turing through Blackwell.
  CUDA COMPILES / CUDA STATICALLY REVIEWED / CUDA NOT HARDWARE TESTED.
- **Fixed: the same share was submitted over and over.** With Kryptex's NEXA
  layout only 32 nonce bits are miner-controlled, and a fixed 6-bit device
  index left 2^26 per GPU: 10 seconds of work, after which the counter wrapped
  and the same shares were found and resubmitted (24 submissions for 2 distinct
  nonces in 80 minutes). A nonce cursor now never hands out a nonce twice for
  the same work, and the device index takes only the bits the GPU count needs.
- **Fixed: pointless reconnections.** The dialect clients dropped a connection
  after 180 s without data, but ERG and NEXA pools only speak on new blocks
  (~2 min, often more): 10 forced reconnections in 80 minutes, each losing the
  pending verdicts and the extranonce. The limit is now 10 minutes.
- **Pool messages that were silently dropped are logged**, sanitized and capped
  per connection: unhandled methods, answers without a usable id, malformed
  verdicts, and verdicts matching no pending share.
- **Large pages say what happened.** "large pages: no" became "active", "off"
  or "FAILED, normal pages: <reason>", the Windows reason being read from the
  process token (no privilege is modified).
- **`--intensity` is honored by the GPU benchmark** of the POW algorithms,
  which always measured full speed before. Measured: 100% 9.71 MH/s, 80% 7.75,
  50% 4.84.
- **A build without a GPU backend no longer fails its example test.**
  `windows_examples_test` validates only the launchers whose algorithms the
  miner under test actually compiled, and says which it skipped.
- **A submitted share now reports its own latency**: the time the CPU reference
  took to verify the candidate (it decides before anything is sent) and the time
  the submission itself took. Until now a latency regression was only visible
  indirectly, as stale shares.
- **Dual mining ran for 3 h 54 against two real pools** in one process:
  Autolykos v2 on Kryptex ERG accepted 195 of 196 shares (one stale at a block
  change) while RandomX on Kryptex ZEPH accepted 90 of 90, with no reconnection
  and no stall. Over 2 h 30 of sampling the working set (2431 MiB), private
  bytes (9367 MiB) and GPU memory (6980 MiB) did not move at all, and the GPU
  held 53.2 MH/s median at 98 W (0.52 MH/s per watt), 46 C edge / 57 C hotspot.
  Hashrate drift between the first and last samples: -1.05%.
- **START/STOP cycles**: four dual cycles, each ended with Ctrl+C, exited with
  code 0 in 2.0 to 2.2 s, left no process behind, and returned the adapter's
  dedicated GPU memory to its starting value; peak private bytes and handle and
  thread counts were identical from one cycle to the next.
- **Fixed in the lifecycle harness**: a campaign whose simulator could not take
  its ports (an earlier campaign still holding them) used to mine against that
  leftover simulator and report `n/a` for every share count, and its recover
  phase looped forever waiting for a statistics file that was never written.
  The simulator's startup is now verified, and the recover loop is bounded.
- **Fixed: `BUILD-INFO.txt` omitted autolykos2, fishhash and nexapow.** The
  manifest shipped in the release package appended them under a CMake test of
  a target not yet declared at that point, so the test was always false. The
  new `build_info_test` compares the manifest with `--list-algorithms` both
  ways.
- **Release packaging with TLS and CUDA verified end to end**: static OpenSSL
  3.6.3 (no OpenSSL DLL), NVRTC bundled, test seams absent, all licenses
  present, and a two-minute `stratum+ssl://` session with the packaged binary
  had 2 of 2 shares accepted (verification 0.3 ms, send 0.1 ms per share).
- **Static analysis** (MSVC `/analyze`) reported 7 warnings in `src/`; all 7
  were checked and are false positives, documented in the phase report.

## [Unreleased] - part 3 (new coins, real pools, audit)

- **FIRO (FiroPoW) on CPU, OpenCL and CUDA.** ProgPoW 0.9.4 with the standard
  Keccak padding, one-block period, 1,300-block epochs, 1.5 GiB initial DAG and
  the November 2025 terminal-epoch rule (epochs above 926 use 650). Checked
  against 35 powkit vectors and against the epoch-650 seed a real Firo pool
  sent; OpenCL 14/14 on AMD `gfx1031`. CUDA compiles only. The one verifiable
  FIRO pool refused a placeholder login, so no real share was submitted; the
  epoch-650 DAG (6.7 GiB) mined 79 CPU-verified shares against the local
  simulator.
- **VRSC (VerusHash 2.2) on the CPU.** New hash, Verus Stratum client and CPU
  session (`--algo verushash`). With no published vectors, the hash is checked
  against three mainnet blocks; an AES-NI/PCLMULQDQ path (11.97 MH/s on 8
  threads, 17× the portable code) is checked bit for bit against the portable
  one. Real pool: 43 of 43 shares accepted by LuckPool with a placeholder
  worker.
- **Return to the preferred pool, and a watchdog for pools that stop sending
  work.** All three pool clients now retry the first endpoint after 10 minutes
  on a backup (doubling up to 60 minutes after each failed attempt, with an
  immediate return to the backup), and leave a pool that keeps the connection
  alive without a new job for 30 minutes.
- **Launchers** for FIRO, VRSC, FIRO+XMR and RVN+VRSC. FIRO and VRSC use plain
  TCP, with the reason in the file: the only FIRO pool's TLS certificate is
  self-signed and LuckPool's had expired on 2026-09-14.
- **TLS built and tested for real.** OpenSSL 3.6.3 (static, vcpkg) now links;
  `tls_selftest` passes, and 2Miners' RVN (Stratum) and ZEPH (CryptoNote) TLS
  endpoints complete the handshake with certificate verification before
  refusing the placeholder login. A refused certificate now says why
  ("self-signed certificate", "certificate has expired") instead of a bare
  `SSL_get_error=1`.
- **XMR launchers could never have connected with TLS.** The TLS ports of
  SupportXMR, MoneroOcean and C3Pool present self-signed certificates, which
  the verifying client refuses; the XMR launchers now use each operator's
  published plain port, with the reason in the file. The root RVN and ETC
  launchers no longer list WoolyPooly hosts that stopped resolving or whose
  certificate chain does not verify.

## [Unreleased] - part 2 (finalization, optimization, deep tests)

- **CUDA builds for real, still no NVIDIA hardware.** Configured and built with
  CUDA Toolkit 13.4 (nvcc, MSVC 19.51) for Turing through Blackwell, zero
  project warnings, CUDA tests skipped without a device. The executable starts
  on a machine without `nvcuda.dll`. The NVRTC DLLs are now copied next to the
  executable after the build, and the error when they are missing says why
  installing the Toolkit is not enough: DLLs load only from the executable's
  folder and System32. CUDA COMPILES and is statically reviewed; no CUDA
  kernel has run on NVIDIA hardware.
- **GPU intensity below 100 delivered far less than asked.** Every sub-20 ms
  idle was rounded up by the Windows timer (15.6 ms), so intensity 80 mined at
  about half its intended rate. Idle time is now owed and paid in sleeps the
  timer honours, with the measured sleep charged and bounded credit
  (`DutyCycleIdle`): +99 % throughput at intensity 80 on the AMD test GPU.
- **Ctrl+C ignored depending on how the miner was started.** Windows passes
  "ignore CTRL+C" from parent to child: `start /b` in a batch file, Git
  Bash/MSYS and launchers using `CREATE_NEW_PROCESS_GROUP` set it, and the
  stop handler was then never called. A 75-minute GPU run started from Git Bash
  was still mining 120 s after Ctrl+C. The miner now restores normal CTRL+C
  processing before installing its handler.
- **CPU affinity and persisted RandomX tuning.** `--cpu-affinity
  none|physical|all` pins RandomX workers using the real core/SMT topology.
  `--cpu-tune performance|balanced|efficiency` measures thread counts ×
  affinity once and stores the choice per miner version, CPU, dataset mode and
  tuning mode in `%LOCALAPPDATA%\FloppaMiner\cpu-tuning.json`: bounded,
  validated read, atomic write. The CPU session of a dual process never
  measures.
- **RandomX measurements settle for 20 s first.** Right after the dataset is
  built, the first 10 s run measured 1.68 kH/s against 3.85–3.89 kH/s steady
  (10 pinned threads, same process). With a 3 s warmup the first `--cpu-tune`
  candidate was measured inside that transient (6 threads: 1.81 kH/s) and lost
  for that reason alone. The tuner now settles once before its first
  candidate, and the RandomX benchmark warms up for at least 20 s. Verified
  with the final build: the first candidate now measures 2.98 kH/s instead of
  1.81 kH/s.
- **Known issue, not fixed: RandomX speed depends on the dataset allocation.**
  On the Ryzen 5 5600X test machine, without large pages, one CPU session kept
  the same threads, pinning, flags, priority and frequency across three dataset
  allocations (seed changes) and measured 2.11, 2.21 and then 3.10 kH/s. Across
  separate processes the same configuration measured 2.33 and then 4.32 kH/s.
  Thread priority (A/B on a live session) and CPU frequency (3.7 GHz
  throughout) were ruled out. The likely cause is memory placement of the
  2.3 GiB dataset in 4 KiB pages; large pages, which need the "Lock pages in
  memory" right, are the known remedy. No affinity or tuning gain is claimed
  until this is resolved.
- **Zephyr launchers.** ZEPH mines `rx/0` through the Monero integration and
  reuses the XMR engine and client; `mine_zeph.bat` and `mine_rvn_zeph.bat` use
  2Miners' TLS endpoints. NEOX keeps no launcher: its KawPow constants match
  Ravencoin, but no operating pool could be verified.
- **Share rule tested on the host.** The KawPow/Etchash comparison
  (`hash <= boundary`, big-endian) is one tested function instead of three
  inline `memcmp`s; tests cover below, equal and above the boundary. CryptoNote
  also refuses a hash above the target and a zero target.
- **Test tooling.**
  - A local pool simulator speaks KawPow Stratum and CryptoNote, with dropped
    connections, garbage lines, seed changes and outages. An outage now also
    cuts established connections: closing the listener alone went unnoticed
    by the miner.
  - New scripts: a resource sampler, a console Ctrl+C sender, a long-run
    harness, and START/STOP and FAIL/RECOVER cycles.
- **Release package.** It now carries the generated example launchers, README,
  configuration reference, `THIRD_PARTY_NOTICES.md` and `LICENSES\` (RandomX,
  nlohmann/json, OpenCL loader and headers, ADL SDK, and the CUDA EULA for CUDA
  builds). The missing nlohmann MIT text was added.
- **Build-time GPU batch size** (`-DFLOPPA_GPU_MAX_BATCH_LOG2`, default 20) for
  batch-size measurements. On the AMD test GPU (KawPow, intensity 100, three
  rotating rounds of 5 × 20 s):
  - 2^19: 25.15 MH/s (−1.37 %);
  - 2^20: 25.50 MH/s;
  - 2^21: 25.67 MH/s (+0.67 %).

  The default stays 2^20: under 1 % is not worth doubling dispatch time to
  about 88 ms, which delays new jobs and raises TDR risk on a display GPU.

## [Unreleased] - universal pass (Monero on the CPU, native GPU + CPU dual mining)

- **Monero (RandomX rx/0) on the CPU.** Built on the reference implementation,
  vendored unmodified (tevador/RandomX v1.2.3). Monero mainnet is still at hard
  fork 16 and monerod v0.18.5 ships RandomX v1.2.2; RandomX v2 is deliberately
  not enabled. JIT, hardware AES and AVX2 Argon2 are used only when the library
  and CPUID with OS state both allow them; W^X JIT by default. The six official
  vectors pass under interpreter, JIT W^X and JIT without W^X; the 2 GiB dataset
  matches the light reference.
- **CryptoNote pool client.** `login`/`job`/`submit`/`keepalived` in its own
  module, not a third Ethereum-Stratum flavor: nonce offset found by walking
  the blob header, 32/64-bit targets as XMRig computes them, NiceHash-style
  pre-filled nonces, shares bound to the connection that issued their job, and
  a pacing rule so a pool alternating seeds cannot force a 2 GiB rebuild per job.
- **Native dual mining.** `--cpu-algo/--cpu-url/--cpu-user/--cpu-pass` run a
  CPU session next to the GPU session in the same process, each with its own
  pools, jobs, nonce space and statistics. `--gpu-algo/--gpu-url/...` name the
  GPU session; mixing them with `-a/-o/-u/-p` is refused as ambiguous.
- **Capabilities, not a growing switch.** Algorithms carry a family and CPU/GPU
  capability; `randomx` on a GPU device is refused at parse time, and every
  Ethash-only entry point refuses another family instead of silently treating
  it as Etchash.
- **`--cpu-mode auto`** is the new default: full memory for RandomX when the
  memory limit covers 2,336 MiB, unchanged light mode for KawPow/Etchash.
- **Windows launchers.** XMR on the CPU and native dual RVN+XMR / ETC+XMR, plus
  RVN+ETC / ETC+RVN converted from two processes to one. XMR failover uses three
  independent operators checked against their own published port lists.
- **Fixed while taking the work over:** `main.cpp` did not compile (a variable
  from another function), the ASan tree reported two hash suites as failed on a
  30 s timeout they need 50 s for, and 801 build files were not git-ignored.
- **Measured, Ryzen 5 5600X:** RandomX full mode 2.73–3.28 kH/s for 6–12 threads
  without large pages (two series at 8 threads differed by 16 %), light mode
  480 H/s. Not a tuning claim; the default thread count was not changed.

## [Unreleased] - sixteenth pass (two untested modules, one of them sizing the DAG)

- **`find_largest_prime()` had no test, anywhere, and it decides the DAG size
  (5/10).** Both `calculate_light_cache_num_items()` and
  `calculate_full_dataset_num_items()` are a single call to it. Get it wrong
  and the cache and dataset are the wrong size for the epoch, every hash
  against them is wrong, and the only symptom is a pool rejecting everything --
  no crash, nothing on screen pointing here. It has also already been wrong
  once (finding Q12, eighth pass: it returned 1 as "the largest prime" for
  small inputs). `primes_test` now checks the property rather than restating
  the algorithm -- for `p = find_largest_prime(n)` it proves p is prime by an
  independently written trial division, that `p <= n`, and that nothing between
  p and n is prime -- and anchors both DAG sizes to Ethash's *published*
  epoch-0 byte counts (16776896 and 1073739904), which come from outside this
  project. 104 checks.
- **`load_config_defaults()` had no test either (4/10).** The existing
  `config_file_test` covered only *where* config.json is found, not what
  happens once it is read -- which is the function that sets the pool, the
  wallet, the intensity and every thermal limit, and decides what a malformed
  file does. Now covered: both pool forms and their precedence, every bounded
  field at and outside its endpoints, truncated JSON, wrong-typed fields, a
  non-string pool entry, and a missing file. 6 checks became 25.
- **A config file could set an out-of-range value and be ignored in silence
  (3/10).** `--intensity 150` on the command line stops with "must be an
  integer between 1 and 100"; `"intensity": 150` in config.json was dropped
  without a word, and mining started at the default. Someone raising a
  temperature limit past the clamp would conclude the limit does not work
  rather than that they mistyped it. Now warned, naming the key, the value, the
  accepted range, and what is being used instead -- still a warning and not a
  hard stop, matching this file's existing "log and fall back" convention.
- **One network-origin log line was unbounded (3/10).** Every string a pool
  sends goes through `sanitize_for_console` before reaching the terminal --
  except the `mining.subscribe` result, which was deliberately exempted on the
  grounds that nlohmann's `dump()` already escapes control bytes so the wrapper
  "would only double-escape". The escaping half of that is right, and it is
  also why there is nothing left to double-escape. What it missed is that
  `sanitize_for_console` does two jobs: it also caps output at 256 characters,
  and a received line may be up to 1 MB. A pool with a large enough subscribe
  result could put close to a megabyte on one console line, on every connection
  and every reconnect.
- **Re-measured, unchanged.** `FLOPPA_PROGPOW_GROUP_SIZE` was found optimal at
  256 several passes ago, before the kernel was rewritten. Swept again on
  gfx1031 now that it has been: 64 -> 18.32, 128 -> 25.03, **256 -> 25.85**,
  512 -> 23.74 MH/s. The default stands.

## [Unreleased] - fifteenth pass (+4.2% on Etchash, measured)

- **One runtime array index was costing 4.2% of Etchash (6/10).** Both Etchash
  kernels read `mix[i % 32u]` once per round. Every other index into that
  32-word array comes from a loop the compiler unrolls, so it is a literal and
  the array lives in registers -- but a single runtime index is enough to force
  the whole thing into scratch memory, and all 64 rounds then read and rewrite
  all 32 words there, on top of the DAG traffic the algorithm is already bound
  by. Carrying that one value forward in a scalar (the inner loop already
  computes it; capturing it costs a comparison against a literal per word)
  buys the array back.

  Measured on gfx1031: **37.21 -> 38.79 MH/s**, three runs against two, no
  overlap between the sets against a run-to-run spread of about 0.05.
  `opencl_etchash_test` passes unchanged -- the values are identical, only
  where they are stored differs.

  Re-verified independently afterwards, because the absolute numbers on this
  machine had drifted down about 2% for *both* algorithms (two kernels that
  share no code, which is the signature of machine state rather than a code
  change). The baseline form was rebuilt from scratch in a separate source tree
  and measured against the current binary back to back: **36.65 -> 38.17 MH/s**,
  three runs against four. +4.1% against the +4.2% first measured -- the same
  effect, and the reason to quote a range rather than a single digit is the
  drift, not the change.

  The thirteenth pass had found this same residue on the CUDA side, measured it
  (a 128-byte `__local_depot` rewritten in full by 8 `st.local.v4` every round)
  and deliberately left it, because the ALU-versus-memory trade could not be
  settled without an Nvidia card. The AMD measurement settles it: same
  algorithm, same structure, same mechanism. Ported, and confirmed in nvcc's
  PTX -- `etchash_search.cu` now has **no local memory at all**, down from
  336 bytes and 311 local accesses at the start of the thirteenth pass.

## [Unreleased] - fourteenth pass (read-only cache, and a launcher that could not connect)

- **Every global load on the CUDA side goes through the read-only data cache
  now (5/10).** None of them did. `const __restrict__` on the two read-only
  pointers of each kernel is what makes nvcc issue `ld.global.nc` instead of
  `ld.global`, routing DAG and header traffic through a cache physically
  separate from L1 -- so the DAG stops evicting the L1-cache lines the KawPow
  kernel reads eleven times per round. It is a statement of fact, not a hint:
  the buffers are separate `cudaMalloc` allocations and nothing writes through
  either pointer. Verified in the generated PTX, before -> after:
  `progpow_search` 0 -> 10, `etchash_search` 0 -> 40, `generate_dag_item`
  0 -> 64. Instruction counts unchanged -- this costs nothing.
- **The Ravencoin solo launcher pointed at the wrong port (4/10).**
  `solo-rvn.2miners.com:6060` -- 6060 is the ordinary `rvn.2miners.com` pool's
  port. The solo pool listens on 7070. The connection would simply have failed,
  and the natural conclusion would have been that solo mining does not work
  rather than that one digit was wrong. Checked against the solo pool's own
  help page, along with every other port in the four launchers: `rvn:6060`,
  `etc:1010` and the rest are correct.
- **Packaging self-heals a CUDA Toolkit installed after the shell opened
  (4/10).** MSBuild resolves the Toolkit directory from a version-named
  variable -- `CUDA_PATH_V13_3` -- that the installer sets only for processes
  started afterwards. A terminal that was already open when CUDA was installed
  therefore builds nothing, and says so as
  `error : The CUDA Toolkit directory '' does not exist`, which names neither
  the variable nor the cause and looks exactly like a broken installation.
  This is the same wall that produced "I can't run package_release.ps1"
  earlier in this project's history. Both packaging scripts now adopt any
  `CUDA_PATH*` the machine has and the process does not, print that they did,
  and add the Toolkit's bin to PATH; the build-failure message names the cause
  if it still fails. Verified by running the packager from a shell with an
  empty `CUDA_PATH` -- the exact state that failed.
- **Measured and deliberately not kept.** `restrict` on the OpenCL kernel's
  pointers, the exact counterpart of the change above: 25.88 MH/s mean over
  four runs against a 25.89 MH/s baseline on gfx1031, neutral. AMD's compiler
  had already established the buffers do not alias. Reverted rather than kept,
  because unlike the Keccak unroll it buys nothing, and `restrict` is a promise
  whose violation is silent -- the wrong thing to add to a consensus-critical
  kernel for no measured gain. The number is recorded next to the signature so
  the next pass does not retry it.
- **Reviewed and found sound, so that the report says so rather than implying
  coverage it does not have:** the dispatcher's shared state (`job` is only
  updated after every GPU thread has been joined -- no race), `NodeRpcClient`
  serialization (the solo poller and a share submission genuinely do share one
  HTTP connection, and it is already mutex-serialized), the GPU stall watchdog
  and thermal policy (both actually called, which is not a given -- the thermal
  policy spent a whole pass being unit-tested and invoked from nowhere), and
  the CPU/GPU dispatch gap (a 1,048,576-nonce batch is ~40 ms against a
  synchronisation window in the tens of microseconds, so under 0.1%).

## [Unreleased] - the Nvidia path was never actually compiled well

Thirteenth audit pass, aimed at the GPU backends. The RTX 5060 report of
~11 MH/s -- roughly a third of what the card should do -- turned out not to be
a tuning problem. Everything below was measured in the generated PTX rather
than guessed at, on a machine with no Nvidia card in it: NVRTC and nvcc compile
without a device, so the code they emit can be inspected anywhere.

- **The Keccak state was living in local memory on every Nvidia card (9/10).**
  Both GPU Keccaks indexed their state array with a value read out of a
  `__constant__` rho/pi table. In OpenCL that is free -- a program-scope
  `__constant` array is immutable, so the compiler folds the read and the index
  becomes a literal. CUDA's `__constant__` is a different thing wearing the same
  name: the host can rewrite it with `cudaMemcpyToSymbol`, so nvcc must treat
  every read as a runtime value, and an array indexed at runtime cannot be held
  in registers. The entire 25-word state was demoted to off-chip local memory,
  thousands of round trips per hash, on every Nvidia card since the CUDA backend
  existed. Spelling the permutation out as 24 literal steps removes it. Measured
  in the PTX: KawPow `ld.local` 96 -> 0, `st.local` 192 -> 0, instructions
  1802 -> 1273; Etchash `ld.local` 97 -> 1, `st.local` 214 -> 16, instructions
  1409 -> 775.
- **Block-wide barriers replaced by warp shuffles in the KawPow kernel (6/10).**
  The two per-round broadcasts went through shared memory and a
  `__syncthreads()` that stopped all 256 threads to hand 16 of them one word.
  A cooperative group of 16 lanes is always inside one warp, so both are now
  `__shfl_sync` -- a register move that synchronizes itself. `bar.sync` 6 -> 1
  (only the L1-cache preload, which is genuinely block-shared), shared memory
  17600 -> 16384 bytes. Deliberately *not* mirrored in OpenCL, where subgroup
  shuffles are an optional extension and the wavefront is 32 or 64 wide.
- **The DAG read is one 128-bit load instead of four 32-bit ones (3/10).** The
  address is always 16-byte aligned; `__align__(16)` on the struct is what lets
  nvcc emit `ld.global.v4.u32`. Neutral on AMD when it was measured there in the
  eighth pass, which is why OpenCL keeps its scalar form.
- **`__launch_bounds__(GROUP_SIZE)` (2/10).** ptxas was budgeting registers
  against a guess at the launch configuration, when the block size is a fact the
  host enforces.
- **A CPU core per GPU was being burned in a spin loop (5/10).** CUDA's default
  wait policy spins whenever there are fewer contexts than logical processors,
  which is every real rig -- one core at 100% for the ~40 ms a batch takes,
  doing nothing. Under `--device both` those are the cores the CPU workers mine
  on, so each card silently cancelled out about one worker. Now
  `cudaDeviceScheduleBlockingSync`, which costs a wakeup of tens of microseconds
  against a batch of tens of milliseconds.
- **The GPU self-test now checks ten nonces, not one (7/10).** It looked at
  nonce 0 alone -- thread 0, lane 0 of group 0, low half of warp 0 -- which
  cannot distinguish a kernel that is right everywhere from one that is right in
  its first sixteen threads. That stopped being hypothetical the moment the
  kernel started deriving a per-group warp mask from `threadIdx.x`. The sampled
  nonces straddle every boundary the kernel has: first and last lane of a group,
  the group in the high half of a warp, the start of the second warp, the last
  thread of the block. Nonce 0 still goes against the published KawPow vector;
  the rest against the CPU reference, computed once for the rig.
- **The rho/pi transcription is checked by a test (7/10).** Replacing a table
  with 24 hand-written pairs in three places trades a lookup the compiler checks
  for something only a human verified. A wrong digit would compile, pass every
  CPU test, and produce wrong hashes on Nvidia only. `kernel_parity_test` now
  re-derives all three sequences from the source text -- including from
  `cuda_keccak.cuh`, which it reads as a file since it cannot link CUDA -- and
  checks them against the canonical permutation rather than against each other.
- **Signed height no longer becomes an unsigned period (4/10).** `-1` is a legal
  height on jobs that carry no block number, and
  `static_cast<uint64_t>(height / 3)` on any other negative value lands near
  2^64: a different generated program, hence hashes that match nothing, with no
  crash and no warning. Not reachable today -- the guard was two layers away in
  two other files -- so it is now stated where the arithmetic is.
- **Measured and deliberately not changed.** The same rho/pi unroll applied to
  OpenCL: 25.90 MH/s against a 25.89 MH/s baseline on gfx1031, three runs each,
  exactly neutral, as the `__constant` semantics predict. Kept anyway, because
  the old form was fast only by a compiler courtesy that no language rule
  guarantees. And the dead `keccakf_rho`/`keccakf_pi` tables it left behind in
  the KawPow OpenCL program are removed.

## [Unreleased] - "is this normal?" is now answerable from the console

Prompted by a real run on an RTX 5060 sitting at 0 shares: nothing was wrong,
but nothing on screen said so either.

- **The status block shows what the pool's target actually costs.** Every
  number there was about us -- our hashrate, our shares found -- and none of
  them said what the pool is asking for, which is what decides how often a
  share appears. It now prints `target: 1 share per ~Xs at this rate`, derived
  from the assigned boundary and the measured rate. Past a couple of days it
  says so in those words rather than printing a large number, because at that
  point it is a misconfiguration and not a wait. (The run that prompted this:
  difficulty-1 target, 2^32 hashes per share, 11 MH/s -- 6.5 minutes per share
  expected, four minutes observed, 54% chance of seeing nothing. Working
  exactly as it should, and impossible to tell.)
- **`mining.set_target` is handled (4/10).** The KawPow-flavor difficulty
  change, observed live from rvn.2miners.com and until now logged as "ignoring
  unrecognized message". Harmless against that pool, which repeats the target
  the notify already carries -- but this is how a KawPow pool applies vardiff
  *between* jobs, and ignoring it means mining against a difficulty the pool no
  longer validates with: too easy and every share is rejected, too hard and
  they never come. Applied to the job already being mined, not just to future
  ones, with the same all-zero and implausibility guards the notify and
  set_difficulty paths have. Verified against a scripted pool that changes the
  target mid-job.
- **`-DFLOPPA_PROGPOW_GROUP_SIZE=N` (5/10).** The work-group size was a source
  constant measured on one AMD card, and the CUDA backend inherits it while
  never having been tuned on Nvidia at all. Sweeping it is now four
  reconfigures instead of four source edits -- the difference between the
  measurement happening and not. `kMaxSearchResults` is derived from it rather
  than being a second independent number, so an override cannot silently break
  the capacity invariant, and a `static_assert` enforces the multiple-of-16
  requirement the lane-cooperative kernel has.

## [Unreleased] - solo mining (Ethereum Classic)

Purely additive: pool mining is unchanged in behaviour, and remains the
default. Nothing below happens without `--solo`.

- **`--solo <node-url>` mines against your own node.** No pool, no fee, the
  whole block if you find one. Solo does not use Stratum at all -- a node
  answers HTTP JSON-RPC and never pushes anything -- so this is a separate
  transport, not a mode flag on the existing one:
  - `net/node_rpc.{hpp,cpp}`: JSON-RPC over HTTP/1.1 built on the existing
    `TcpConnection`, so it inherits the bounded timeouts, cancellable connect,
    abort latch and TLS that took several passes to get right there. Adds HTTP
    framing, HTTP Basic auth (a Bitcoin-family node requires it), and one
    reconnect-and-retry so an idle keep-alive being dropped never surfaces as a
    mining error.
  - `net/eth_solo_client.{hpp,cpp}`: `eth_getWork` polled every 500 ms,
    `eth_submitWork` for solutions. No extranonce (nobody else is searching
    this block, so the whole 64-bit space is yours), no pending-submit table
    (the node answers on the spot), and every new header is a new block.
  - `net/work_source.hpp`: the interface both the pool client and the solo
    client implement, shaped from what `main.cpp` already called on
    `StratumClient`. The mining loops never learn which one they are driving --
    which is what stops solo from becoming a second copy of them.
  - `TcpConnection` gained `recv_bytes()` and `send_raw()`; `recv_line()` is
    now a wrapper over the same shared reader rather than a second copy of the
    TLS/timeout/teardown logic.
- **Kawpow solo is refused, with the reason.** `--solo -a kawpow` stops at
  argument parsing. Ravencoin's `getblocktemplate` makes the *miner* assemble
  the block -- coinbase transaction, merkle root, serialization -- which is
  consensus-critical code that does not exist here. Refusing is the honest
  answer; half-implementing it would mine blocks that pay nobody.
- **Contradictory options are rejected rather than silently resolved.**
  `--solo` with `-o/--url`, or with `-u/--user` (the block pays whatever
  address the *node* is configured to mine to, not one this miner names).
  A malformed `--solo` URL fails at startup, before GPU init.
- **Four launch scripts**, replacing the two: `launch_ravencoin_pool.bat`,
  `launch_ravencoin_solo.bat`, `launch_ethereum_classic_pool.bat`,
  `launch_ethereum_classic_solo.bat`. Each states the odds plainly -- one GPU
  solo is months per block on Ravencoin and years on Ethereum Classic. The
  Ravencoin solo script explains why true solo is unavailable and points at a
  solo *pool* instead. Both packaging scripts now enumerate `launch_*.bat`
  rather than naming two files, so this split could not ship a package missing
  half of them.
- **Verified end to end on real hardware** against a scripted fake node: 116
  solutions submitted and accepted at 36.8 MH/s, plus the 401-without-
  credentials path, the credentials-in-URL path (with an `@` inside the
  password), and node-unreachable. `node_rpc_test` covers the URL parser's 20
  cases with no network. 28 tests, 100% pass; the five network tests confirm
  the pool path is untouched.

## [Unreleased] - one binary for AMD and Nvidia

The CUDA Toolkit was installed on the development machine, which made three
things possible for the first time: compiling the CUDA backend at all,
measuring what a CUDA-enabled binary costs on an AMD card, and finding two
defects that only appear once a build leaves the machine that produced it.

- **Every CUDA source compiles.** The ninth pass rewrote `CompiledModule`,
  `set_algo`, `cuInit` checking, the 64-bit boundary signature and the node
  guard entirely blind -- no toolkit here, so none of it had ever been through
  nvcc. It all builds clean, with one warning silenced (`C4211`, from the
  `.stub.c` nvcc generates itself, not from this project's code).
- **Ahead-of-time kernels were built for a single architecture with no PTX
  (6/10).** Nothing set `CUDA_ARCHITECTURES`, so CMake emitted
  `-gencode arch=compute_XX,code=sm_XX` -- SASS for one architecture and no PTX
  at all. KawPow is unaffected (NVRTC compiles it at runtime for the actual
  device), but `generate_dag_item` and `etchash_search` are compiled by nvcc,
  and on any card other than the build machine's the driver has nothing it can
  use: `cudaErrorNoKernelImageForDevice` at the first DAG build. Exactly the
  failure a "build here, run there" handoff produces. Now a version-gated list
  of real architectures (75/80/86/89/90, plus 100/120 on CUDA >= 12.8) with a
  `-virtual` entry so PTX is embedded for forward compatibility.
  `-DFLOPPA_CUDA_ARCHITECTURES=native` stays available for a fast local build.
- **A CUDA build refused to start on any machine without the Toolkit (5/10).**
  Measured rather than assumed: of the three CUDA libraries linked, only NVRTC
  ends up as a load-time import (cudart links statically, nvcuda resolves
  lazily). That one import is enough for `STATUS_DLL_NOT_FOUND` before `main()`
  -- on an AMD-only machine, where the OpenCL backend inside would have worked
  perfectly, and on an Nvidia machine that has only the driver. NVRTC is now
  delay-loaded, with an availability probe before first use so a card-present /
  Toolkit-absent machine gets a clear per-card error instead of a hard crash.
  Verified: with no CUDA directory on PATH at all, the combined binary starts
  and mines on AMD.
- **No performance cost, measured.** Interleaved A/B on gfx1031, three rounds:
  OpenCL-only 26.08 MH/s mean, OpenCL+CUDA 26.12 -- inside the run-to-run
  spread.
- **GPU tests skip instead of failing when the hardware is absent (3/10).**
  Enabling CUDA on this AMD-only machine turned four `cuda_*` targets red for
  no reason. They exit 77 and CTest is told to read that as skipped -- the same
  mistake `config_file_test` and `tls_selftest` each made, and the same fix.
  31 tests, 100% pass, 4 skipped.

## [Unreleased] - per-card DAG builds run in parallel

- **Every GPU builds its epoch DAG at the same time now (5/10 on a multi-GPU
  rig).** It was a plain sequential loop: card 0's multi-gigabyte DAG built to
  completion, then card 1's, and so on, with the whole rig hashing nothing
  throughout. Invisible on one GPU; on five it is five times the stall at every
  epoch change, which can run into minutes of dead time. The builds are
  genuinely independent -- each miner owns its own OpenCL context/queue or CUDA
  device, and the shared EpochContext is read-only -- and
  `run_multi_gpu_benchmark()` had always measured the cards this way. Same
  shape, applied to the path that actually mines. Failure handling is unchanged
  in substance, only moved: each thread records its outcome and the caller
  applies them in card order, so the console reads exactly as before.
  (`std::vector<char>`, not `std::vector<bool>` -- the latter is a bit-packed
  proxy container and concurrent writes to distinct elements are a data race,
  not the independent stores they look like.)

## [Unreleased] - a release could ship unable to mine on Nvidia, silently

Reported from a real run on an RTX 5060: the packaged binary failed at the
first DAG build with the OpenCL allocation-cap error. Not a new bug -- the
known Nvidia/OpenCL dead end the CUDA backend exists to route around -- but
the packaging let it out the door.

- **A release built without a CUDA Toolkit has no CUDA backend, and nothing
  said so (7/10).** Optional backends are resolved at *configure* time on the
  build machine and are then invisible from outside the binary. This one was
  packaged on a machine with no CUDA Toolkit, so Nvidia cards get claimed by
  OpenCL, whose driver caps a single allocation near a quarter of VRAM -- far
  under the multi-GB DAG. Hard failure on every current epoch, every Nvidia
  card, no runtime workaround. Same shape as the TLS defect: the danger is not
  the missing feature, it is that a lesser artifact is indistinguishable from a
  complete one.
  - CMake now generates `BUILD-INFO.txt` from the capabilities it actually
    resolved (TLS / CUDA / OpenCL / AMD ADL / test seams) and it ships inside
    the package, so "what is in this binary" travels with the file.
  - A configure-time `message(WARNING ...)` fires when CUDA is absent -- not a
    fatal error, since an OpenCL-only build is perfectly valid for AMD.
  - `package_release.ps1` reads that manifest back (rather than re-deriving the
    answer, so the two cannot disagree), warns prominently, and gained
    `-RequireCuda` alongside `-RequireTls`.
- **Output-directory cleanup no longer dies on an antivirus lock (2/10).**
  Mining binaries are flagged on behaviour, and on this machine the packaged
  `.exe` gets locked mid-scan; `Remove-Item -Recurse -Force` then threw a raw
  `UnauthorizedAccessException` half-way through, leaving a partly-emptied
  directory and a stack trace naming nothing useful. Now retried, then failed
  with a message that names the likely cause.

## [Unreleased] - TLS releases are actually possible now

The packaging fix above ended with "this machine cannot build a TLS release".
That is no longer true.

- **OpenSSL via vcpkg, `x64-windows-static`.** Not the usual Windows OpenSSL
  installer: this project pins `CMAKE_MSVC_RUNTIME_LIBRARY` to the *static* C
  runtime so `floppaminer.exe` needs no Visual C++ Redistributable on the
  machine it runs on, and the stock OpenSSL builds are linked against the
  dynamic runtime -- mixing them fails with LNK2038. The static triplet is the
  only option that keeps the binary self-contained. Verified: the packaged
  6 MB `FloppaMiner.exe` imports nothing but Windows system DLLs.
- **`CMakeLists.txt` picks up vcpkg automatically**, before `project()` (after
  it, `CMAKE_TOOLCHAIN_FILE` is already read and setting it does nothing).
  `VCPKG_ROOT` first, then `C:/vcpkg`; never overrides an explicit toolchain,
  and a machine without vcpkg configures exactly as before. The triplet is
  derived from the runtime setting rather than left to a default that
  contradicts it.
- **`package_dev.ps1` no longer forces TLS off.** That flag existed only
  because CMake hard-failed without OpenSSL; the dev package is the one handed
  to someone else to test with, so it should exercise the same TLS path the
  release does.
- **`tls_selftest`'s negative cases were passing for the wrong reason (2/10).**
  It caught any exception and reported "TLS against a plaintext port correctly
  failed" -- so once the pool it targeted stopped resolving, it printed OK
  while testing nothing. Observed live: the message it reported as success was
  "DNS resolution failed ... 11002". It now requires the failure to come from
  the TLS layer, reports SKIPPED (not OK) when the host is unreachable, and
  adds the check that actually matters for audit finding S4: a valid
  certificate issued for the *wrong hostname* must be rejected. All three
  cases pass for the right reasons.

## [Unreleased] - release packaging fixed

`package_release.ps1` could not run at all. Three separate defects stacked up
behind that one symptom.

- **The documented production build never compiled (4/10).** `CMakeLists.txt`
  has said since the fourth pass that `-DFLOPPA_BUILD_TESTS=OFF` is the
  production configuration and that "the test that needs [the seam] is not
  built either". Only `socket_restore_blocking_test` was guarded;
  `stratum_fuzz_test` also calls a `FLOPPA_TESTING`-gated seam and was declared
  unconditionally, so the production configuration failed to compile. Nobody
  had ever built it, and the comment claiming otherwise is why nobody noticed.
  The whole test section is now inside the guard.
- **Every packaged release therefore shipped with `FLOPPA_TESTING=1` (3/10)** --
  including `set_connect_restore_blocking_failure_for_test()`, a process-wide
  switch that deliberately breaks every connection, in a binary handed to other
  people. Not reachable from the command line, so dead weight rather than a
  live hole, but exactly what the option exists to prevent.
  `package_release.ps1` now passes `-DFLOPPA_BUILD_TESTS=OFF`.
- **The eighth pass's own TLS fix over-corrected (5/10).** Requiring TLS with a
  hard stop made the script unrunnable on the machine this project is developed
  on -- no OpenSSL dev package there, only Git's `openssl.exe`. A release script
  that cannot run is not safer than one that warns; it just gets bypassed. What
  actually closes the original defect is that a no-TLS package must be
  *distinguishable*, not impossible: the script now tries TLS, and on a
  toolchain that cannot provide it prints an unmissable explanation and
  produces `FloppaMiner-no-tls.exe`. `-RequireTls` restores the hard failure for
  publishing and CI.
- **CMake's explanation was invisible (3/10).** With `$ErrorActionPreference =
  "Stop"`, `2>&1` on a native command makes PowerShell throw on cmake's first
  stderr line, truncating `message(FATAL_ERROR ...)` to
  `"CMake Error at CMakeLists.txt:139 (message):"` and nothing else -- so the
  guidance written into CMakeLists.txt never reached anyone. The script captures
  and re-prints CMake's real output now.
- The release builds only the `floppaminer` target, in its own `build_release\`
  tree, instead of building all 27 test executables and then copying one out of
  the developer's `build\`.

## [Unreleased] - ninth pass (CUDA alignment, concurrency, kernel false negatives)

Targeted pass on three axes. Full detail in AUDIT_REPORT_9.md.

### CUDA backend alignment

- **OpenCL/CUDA kernel parity is now a test (5/10).** The two backends have
  drifted twice (R6 reached CUDA and not OpenCL; the 64-bit filter had to be
  hand-applied to four kernels) because the CUDA side only compiles on a
  machine with a CUDA Toolkit and this one has none -- every CUDA edit is
  written blind. `kernel_parity_test` compares the two search preambles on
  everything dialect-independent (every `#define` and its value, the Keccak
  and domain-separation tables digit for digit, barrier count, the 64-bit
  filter, the generated-body signature) and links neither backend, so it runs
  in CI too. It immediately caught a flaw in itself: the constant extractor
  read only hex, so two of four table comparisons were passing vacuously.
- **`cuModuleUnload` without selecting the owning device (4/10)** -- the same
  bug class audit finding N3 fixed for `cudaFree`, left unfixed for modules.
- **`CudaMiner::set_algo(Etchash)` leaked both the live and the precompiled
  KawPow module (3/10)** -- the OpenCL twin got this fix last pass.
- Both DAG builders now fail loudly past 2^32 nodes instead of silently
  wrapping a 32-bit `start_index`: the 64-bit widening previously stopped at
  the kernel argument boundary, which looks done and isn't.
- `cuInit(0)`'s result is checked; the CUDA gid is widened before the add.

### Concurrency

- **The multi-GPU shared state is testable, and tested (5/10).**
  `GpuOwnershipTable` and `GpuFailureTracker` lived in main.cpp's anonymous
  namespace -- unreachable by any test, and the two most contended objects in
  the program (audit finding Q2: "there is nothing to instrument where the
  risk is"). Extracted unchanged to `gpu/gpu_fleet_state.hpp`, plus a 25-check
  contention test: 8 threads hammering the ownership table for torn reads,
  5 threads racing to fail the same card, 12 threads resolving the same job.
  Passes under AddressSanitizer.
- `GpuFailureTracker` no longer writes to the console or sets the global stop
  flag from inside its own lock -- a console write under a mutex every
  dispatcher contends on. It returns a verdict; main.cpp does the side effects.
- **The project's only nested lock acquisition is gone (3/10).** The status
  block held `status_lines_mutex` while calling `failures.is_failed()` per
  card. Not a deadlock -- nothing takes them the other way -- but "no cycle"
  is a property somebody has to re-derive on every change. One snapshot call
  removes the question.
- Failure-tracker indices are bounds-checked.

### Kernel correctness

- **False negatives are now tested, not caveated (3/10).** Every prior pass
  closed by saying only a differential comparison against a reference miner
  could rule them out. The reference already existed: the CPU implementation.
  A GPU that computes the wrong hash cannot produce a *bad* share (the host
  re-derives everything from the nonce) -- it produces a *missing* one, which
  is invisible in production. The new differential test checks 1280 nonces
  across 5 periods: every one returned exactly once, no duplicates, none out
  of range, 30 full bit-exact digest comparisons against the CPU, and the
  boundary filter proven inclusive at equality and exclusive above it. 52/52.

### Build and test hygiene

- `/W4` no longer applies to the vendored OpenCL ICD loader, which pulls in
  `<d3d10.h>` and produced 16 C4201 warnings from Microsoft's own SDK headers
  on every clean build -- burying any real warning from this project's code.
- `config_file_test` treats a failed setup `chdir` as a skip, not a product
  failure. A test must fail on the property it tests, never on its scaffolding.
- Tests that can die hard (threads + sockets) now write unbuffered, so a
  crash or timeout kill no longer discards everything they had printed.
- `FLOPPA_FUZZ_TRACE=1` makes the fuzz harness log which line it is on.

## [Unreleased] - eighth pass (full scan + refactor, measured on real hardware)

Full independent scan of every file, with direct fixes. What separates this
pass from the seven before it: everything GPU-related was **measured on real
hardware** (AMD gfx1031 / RDNA2), not just read. Two static-analysis
conclusions from pass 7 turned out to be wrong once measured, and are recorded
as such rather than quietly dropped. Full detail in AUDIT_REPORT_8.md.

### Hardware safety

- **Thermal protection is actually wired in (9/10).** `hw/thermal_policy.hpp`
  existed, was unit-tested, and was called from nowhere -- the running miner
  had no thermal protection at all. Now read by every GPU dispatcher on its own
  3-second cadence, independent of `--hwinfo` (a display flag must not gate a
  hardware cutoff): over the limit throttles the card's effective intensity,
  past limit+margin takes it out of service while the others keep mining.
  Limits are tunable via `--temp-limit`, `--temp-limit-hotspot`,
  `--temp-limit-mem`, `--temp-shutdown-margin` and matching `config.json` keys.
  Coverage is AMD+Windows only; the miner now says so in red at startup, per
  card, instead of implying protection it does not have.
- **Stall watchdog (8/10).** A hung driver call left a card at 0 H/s
  indefinitely with the process perfectly alive and its last status block
  frozen. Per-card heartbeats (updated after every batch and around every known
  long call) drive a two-stage watchdog: warn at 120s, `_Exit(3)` at 600s so a
  supervisor can restart -- a blocking OpenCL/CUDA call cannot be cancelled, so
  even an orderly shutdown would hang in `join()` forever. Decision logic
  extracted to `gpu/gpu_stall_watchdog.hpp` with its own test.

### Security / release integrity

- **`package_release.ps1` was building every release without TLS (8/10).** It
  passed `-DFLOPPA_ENABLE_TLS=OFF` unconditionally, so `--tls` and
  `stratum+ssl://` failed at runtime in every packaged binary -- the exact
  failure mode pass 6 turned into a `FATAL_ERROR`, reintroduced downstream of
  the guard. TLS is ON by default now; `-NoTls` is an explicit switch that
  warns and renames the output `FloppaMiner-no-tls.exe`.
- **Concurrent use of one OpenSSL `SSL` object from two threads (7/10).**
  `SSL_read` on the reader thread and `SSL_write` from any mining thread, with
  nothing serializing them -- undefined behaviour on every TLS connection under
  load. Now serialized by a dedicated lock, with the *waiting* done outside it
  (poll the raw socket, then decrypt) so the fix does not reintroduce a freeze.
- **The pool no longer controls host CPU load (6/10).** The GPU filter was 32
  bits wide, so a low-difficulty target produced hundreds of candidates per
  batch, each costing a full light-mode re-hash on the dispatcher thread.
  Widened to 64 bits in all four kernels: same false-positive rate divided by
  2^32, and measured at exactly zero cost.
- KawPow submissions now get the same extranonce-prefix guard the
  EthereumFamily path already had.

### Stability

- **Multi-gigabyte VRAM leak on two DAG-build error paths (7/10).**
  `clSetKernelArg(0, start_index)` and `clFinish` inside the dispatch loop used
  the bare `check()`, throwing past the hand-rolled cleanup -- on exactly the
  path that is immediately followed by a recovery allocating another DAG.
  Replaced with RAII.
- **`submit_share()` no longer freezes the whole rig during a reconnect
  (6/10).** `send_line()` took the mutex the reader thread holds for an entire
  reconnect (DNS + 15s connect + TLS handshake); every mining thread queued
  behind it. Bounded 250ms wait now, and a dropped share instead of a stopped
  rig.
- **`disconnect()` no longer blocks ~15s (6/10)** inside an in-flight
  `connect()`, via a latched abort flag the connect loop polls.

### Performance (all measured, 3 runs per point, spread < 0.05 MH/s)

- **`GROUP_SIZE` 128 -> 256: +2.8%** (24.69 -> 25.38 MH/s). Swept 64/128/256/512;
  the curve is occupancy-shaped because `l1_cache` is a flat 16 KiB per
  work-group regardless of group size.
- **OpenCL `rotate()` builtin: +0.7%** (25.38 -> 25.55 MH/s). The old comment
  said "deliberately not the builtin, to pin behavior"; `rotate` is specified
  as rotate-left modulo the width, which is exactly what the masked-shift form
  computed, on every input. Bit-exact against all 13 official vectors.
- **Results readback: ~9 KB -> 8 bytes per batch.** Count+canary first, results
  only if there are any.
- **Net: +3.4%** (24.71 -> 25.55 MH/s), interleaved A/B to cancel thermal drift.
- **Rejected after measurement:** removing 1040 of the kernel's ~2100 block
  barriers. The pass-7 analysis was correct that they are provably unnecessary,
  and the result is bit-exact -- but it is **6% slower** (24.71 -> 23.26 MH/s).
  On GCN/RDNA the barrier keeps a group's 16 lanes issuing their DAG read in
  the same cycle, which is what coalesces it; the kernel is bandwidth-bound,
  not synchronization-bound. Reverted, with the number recorded in the source.
  Two further micro-optimizations measured exactly neutral (vectorized DAG load,
  vectorized l1 preload) and were not kept.

### Build / CI

- **CI was red on every run (6/10).** The name-regex filter missed
  `gpu_epoch_switch_test` (needs a real device, exits 1 without one) and wrongly
  excluded two pure host-side tests. Replaced with a `needs_gpu` CTest label set
  where the targets are declared. 19 non-GPU tests now run in CI, up from 17.
- `.gitattributes`: `git diff` was reporting 4974 changed lines in `main.cpp`
  where `--ignore-all-space` showed 86.
- `static_assert` enforcing `kMaxSearchResults >= 2 * kProgpowGroupSize`, which
  had silently become an equality.

### Architecture

- **The per-GPU dispatch loop exists once (5/10).** `run_gpu_path()` and
  `run_both_path()` each carried an identical ~230-line copy differing in two
  expressions, so all seven prior audit findings that touched a dispatcher had
  to be applied twice by hand -- which is exactly how the OpenCL and CUDA DAG
  kernels diverged. One `run_gpu_dispatcher()` now.

### Second sweep (files the first pass did not reach)

- **One version, everywhere (3/10).** `perform_handshake()` announced
  `FloppaMiner/0.2` to EthereumStratum pools and `FloppaMiner/0.1` to KawPow
  ones -- two hardcoded literals five lines apart -- and the packaged `.exe`
  carried no version resource at all. `project(FloppaMiner VERSION 0.2.0)` is
  now the single source, feeding a generated `version.hpp` and a full
  `VERSIONINFO` block. Verified on the wire and in File Properties.
- `sign_release.ps1` used `/t` (SHA-1 Authenticode timestamp) alongside a
  SHA-256 file digest; now `/tr` + `/td SHA256` (RFC 3161).
- Removed a dead `<sstream>` include.

### Smaller corrections

- Thermal throttle was compounding its own output (an oscillator, not a
  controller) -- a bug in this pass's own first draft, caught and fixed.
- OpenCL DAG kernel's `out_base` widened to 64 bits, matching the CUDA fix R6
  that its twin never received.
- One `current_job()` snapshot per status block instead of three, so the job id,
  height and target can no longer come from three different jobs.
- Leaked precompiled KawPow program when switching to Etchash.
- `wait_for_resolvable_job()` now sleeps interruptibly.
- `find_largest_prime()` no longer reports 1 as prime for tiny inputs.
- Rejection alert takes `submit_mutex_` once, not twice.
- `launch_ethereum_classic.bat` gained the TLS warning its Ravencoin twin had.
- Fixed `target=0x0x0000ffff...` in the new-job log line.

## [Unreleased] — fifth pass (external review, DS1-DS10)

Ten findings from an external automated review. None was an observable defect;
several rested on wrong premises (documented per item in AUDIT_REPORT_5.md).
Each was implemented in its sane form: hardening where it holds, warn-only
where rejecting would hurt a legitimate setup, and documented decisions where
the "fix" the review asked for would have been wrong.

### Hardening

- **DS1 — TLS security level pinned to 2.** Rejects sub-112-bit crypto and
  SHA-1 signatures regardless of how the linked OpenSSL was configured.
  Client-side OCSP/CRL checking deliberately not added: Let's Encrypt shut
  down OCSP in 2025, and CRL fetching would need an HTTP client (a new
  dependency) with no good failure policy. Decision documented in code.
- **DS5 — canary word behind the GPU results buffer.** Written by the host,
  never touched by any kernel (OpenCL and CUDA); checked after every readback.
  A kernel defect writing past its results array now surfaces as a loud
  per-GPU error feeding the existing recovery path, instead of silently
  corrupted submissions.
- **DS7 — process-wide DLL search-path hardening.** `SetDllDirectoryW(L"")` +
  `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` at the top of
  `main()`: the current directory and PATH are out of every later dynamic
  load. (The review's premise was wrong -- OpenCL/CUDA/OpenSSL are load-time
  linked, not LoadLibrary'd -- but the hardening is right for the loads that
  do exist.)
- **DS10 — exploit-mitigation compile/link flags.** MSVC: `/guard:cf` (CFG);
  /GS, ASLR and DEP were already defaults, now stated in CMakeLists.txt so
  nobody "re-adds" them. GCC/Clang: `-fstack-protector-strong`,
  `-D_FORTIFY_SOURCE=2` outside Debug, RELRO+now on ELF. nvcc sees none of
  them (same language-guard as /W4).

### Robustness against a hostile pool

- **DS3 — plausibility warning on pool-assigned targets.** A boundary easier
  than 2^12 hashes/share or harder than 2^80 now logs a red warning (once per
  distinct boundary). Warn-only by design: the miner mines, it doesn't
  referee.
- **DS4 — incoming message rate limiting.** >120 messages/10 s warns;
  >1200/10 s disconnects, counting toward the existing failover machinery, so
  a flooding pool is treated exactly like a failing one. A pool can no longer
  pin a core with job churn indefinitely.

### Privacy / least privilege

- **DS2 — red banner when running elevated (admin/root).** Warns, never
  refuses: an elevated remote session is a choice the operator may have made
  deliberately.
- **DS6 — pool password scrubbed from memory** at `StratumClient` destruction
  and at `main()` exit (volatile-write wipe). Honest limits documented: the
  command line itself stays OS-visible, and the typical value is literally
  "x".
- **DS8 — wallet masked in recurring log lines** (`RKAHzo...rig0` style). The
  one-time config echo deliberately keeps the full wallet -- that is where a
  typo gets caught before shares go to a stranger.
- **DS9 — optional mutual-TLS client identity** (`--tls-client-cert` /
  `--tls-client-key`, both-or-neither enforced at parse). No public pool uses
  this; exists for private pools behind a client-cert proxy.

## [Unreleased] — fourth audit pass

Four findings, all of them consequences of the third pass rather than
pre-existing defects: the address cache introduced in R1-ter had no way to be
retired by the layer that could actually detect a stale address, and the
counter introduced in F4-ter-b measured the wrong quantity.

### Observable defects

- **A — a pool that moved could be unreachable for the whole cache TTL.**
  Symptom: connect succeeds, handshake fails, retry in 5 seconds, forever —
  zero shares, and logs that blame the pool rather than a stale address. Root
  cause: `TcpConnection::connect()` reset its consecutive-failure counter the
  moment the *TCP* handshake succeeded, so an address that answers TCP but
  fails Stratum (load balancer still up, host reparked, ISP interception page)
  was never retired by anything. `StratumClient` now calls the new
  `invalidate_cached_address()` when -- and only when -- the TCP connect
  succeeded and the Stratum handshake then failed. That last distinction is
  itself a fix (A-bis): scoping the call to the whole connect+handshake block
  also retired the address for a plainly unreachable pool, putting
  `getaddrinfo()` back on every reconnect attempt -- the exact cost R1-ter
  existed to remove. TCP failures stay `cached_failures_`' job; a cancellation
  retires nothing.
- **B — the unanswered-submission alert latched on permanently.** Symptom:
  after enough hours, a warning once a minute for the rest of the session on a
  perfectly healthy pool. Root cause: `unanswered_submits_` was a session-long
  total, so eight stragglers accumulated over days crossed the threshold and
  nothing could ever bring it back down. It now counts *consecutive*
  non-responses and is reset by any answer.

### Hardening

- **C — the test-only failure-injection seam is no longer in the shipped
  binary.** `set_connect_restore_blocking_failure_for_test()` and its global
  are compiled only when `FLOPPA_TESTING` is defined, which the new
  `FLOPPA_BUILD_TESTS` CMake option (default `ON`) does. A process-wide switch
  that breaks every connection has no business in a production build even
  unreachable; this also drops an atomic load from the connect path.
- **A-bis — the address-cache comment in `socket.hpp` names
  `kCachedAddressTtl` instead of restating its value,** which had already gone
  stale within the same pass (it still said 30 minutes after D changed it to 5).
- **D — the address cache TTL is 5 minutes, not 30.** The cache knows nothing
  about the TTL the DNS server publishes, and pools that do fast failover
  deliberately publish 30-300 second TTLs. 5 minutes still covers 60 reconnect
  attempts without a single resolution, which is the entire point of the cache.

## [Unreleased] — third audit pass

A finishing pass: no severe defects remained, so this is three observable
defects, five design limits worth closing before the codebase grows, and three
comments that described something other than what the code did.

### Observable defects

- **N5 — the reader thread could spin at 100% of a core, permanently.**
  Symptom: one core pinned, no jobs processed, the connection torn down and
  reopened every 180 seconds to do it again. Root cause: `connect()` ignored
  the return value of the call restoring the socket to blocking mode, and a
  socket left non-blocking makes `recv()` return a code the reader loop reads
  as a timeout, so it retries without sleeping. A failed restore is now a
  failed connect.
- **N6 — a dead GPU vanished from the exit code.** Symptom: on a rig, a card
  failed overnight, the session correctly carried on with the survivors, and a
  Ctrl+C the next morning exited 0 — so a supervisor saw a clean shutdown and
  reported nothing. Root cause: four early return paths hardcoded `0` while
  only the normal exit consulted the failure tracker. All exits now go through
  one shared expression.
- **R1-ter — Ctrl+C during a reconnect could still take 5-40 seconds.**
  Symptom: shutdown far past the 2-second target when the pool's DNS was slow
  or dead. Root cause: `getaddrinfo()` is blocking with no portable
  cancellation, and a reconnect loop re-resolved on every attempt. The address
  that last connected is now cached (30 min, invalidated after 2 consecutive
  failures), which removes DNS from the reconnect path entirely.

### Design limits closed

- **F4-ter-a — the rejection alert could never fire for a mid-session
  failure.** Root cause: the rate was cumulative over the whole session, so
  after 5,000 good shares a pool rejecting 100% needed 1,667 rejects to cross
  25%. The alert now reads a 64-answer sliding window; the cumulative counters
  stay for display.
- **F4-ter-b — a pool that never answers submissions raised no alarm at all.**
  Root cause: the alert only ran when a response arrived, so "no responses
  ever" was unreachable by construction, and unanswered submissions expired
  silently. Timed-out submissions are now counted and warned about;
  submissions in flight when a connection drops are discarded on reconnect so
  a network outage doesn't look like an unresponsive pool.
- **N7 — `FD_SET` could corrupt the stack on POSIX.** Root cause: a descriptor
  ≥ `FD_SETSIZE` (1024) writes past the end of `fd_set`. Unreachable with one
  socket, but `poll()` removes the whole bug class; Windows keeps `select()`,
  where the limit works differently.
- **C4-ter — a rejected job could still move the session height anchor.** Root
  cause: the anchor update ran before the header/target were parsed, so a job
  that failed those checks had already shifted the reference. The check is now
  pure and the anchor moves only after every validation passes.
- **N8 — losing every GPU stopped the CPU too, in `--device both`.** Root
  cause: the failure tracker always set the global stop flag. It is now
  parameterized: `--device gpu` stops (nothing left to do), `--device both`
  keeps its CPU threads and says loudly why.

### Comment/code inconsistencies

- **D1 — the Etchash drift tolerance was documented as 4 epochs but was 2.**
  Root cause: the constant was typed as a literal 30,000, the *pre*-ECIP-1099
  epoch length; this project implements only the post-Thanos 60,000. Both
  drift constants are now derived from the algorithms' own epoch lengths.
- **D2 — a comment claimed a dead card's nonce range was reclaimed.** Root
  cause: it said "bounded and temporary" while the sentence before it stated
  the agent count deliberately doesn't change, so the range is never reused.
  Reworded to what the code does, with the reason.
- **D3 — a comment credited cleanup to a destructor that owns nothing.** Root
  cause: the cancellation path in the OpenCL DAG builder releases all four
  OpenCL objects explicitly, but the comment attributed it to `GpuDag`'s
  destructor — which is only constructed at the end of the function. A reader
  trusting it could have deleted the releases and leaked gigabytes of VRAM.

## [Unreleased] — second audit pass

A second review, run after the first batch of fixes landed. It found one fix
that made things worse, two applied to the wrong execution path, four defects
introduced by the new multi-GPU support, and three fixes that were incomplete.
Format below: identifier, the symptom a user would actually observe, and the
root cause in one sentence.

### Regressions from the first pass

- **F1-bis — the GPU spent ~95% of every job re-hashing nonces it had already
  tried.** Symptom: hashrate reported normally but real work collapsed by a
  factor of 20-50, duplicate shares were re-submitted on every pass, and the
  displayed MH/s became fiction after the first second. Root cause: the first
  pass fixed nonce-slice overrun by wrapping the counter, but kept a fixed
  16-bit thread-index field, leaving each agent only 16.7M nonces against a
  24-bit extranonce — 0.55 seconds of work for a 30 MH/s card. Ranges are now
  sized from the real agent count (a GPU gets ~1.03e12 nonces, ~34 minutes at
  500 MH/s), and batch start/size are decided together before dispatch so a
  batch can no longer straddle into a neighbour's range.
- **F5-bis — on Ethereum Classic pools, the miner could run all session at
  full speed and never find a single share.** Symptom: perfectly healthy
  hashrate, zero shares, no warning. Root cause: the first pass added the
  all-zero-target check to the KawPow handler, but the exposed path is
  EthereumFamily, where the target arrives in a separate
  `mining.set_difficulty` — a pool sending `mining.notify` first (legal and
  common) started mining against the still-all-zero initial target. Such jobs
  are now held until a real target arrives, `hex_to_bytes_padded` rejects an
  empty/`"0x"` string instead of padding it to zeros (which also stops an
  empty seed hash silently resolving to epoch 0), and a watchdog warns if no
  usable target arrives within 3 minutes.
- **F4-bis — a pool rejecting every share still showed a healthy "pool"
  hashrate, and the accepted counter could be inflated by unrelated
  messages.** Root cause: three gaps in the first pass — nothing watched the
  rejection rate (the counters only scrolled past in a status block), any
  message carrying a non-null `id` was counted as a submit response, and
  `pool_hps` was computed from submissions rather than acceptances. Added a
  rejection-rate alert (>25% over ≥8 answered shares, at most once a minute,
  quoting the pool's own last reason), a bounded id→submission table so only
  real submit responses count, and per-agent acceptance attribution so every
  `pool:` figure reflects what the pool actually credited.
- **R1-bis — Ctrl+C still took up to ~21 seconds during a reconnect, and
  seconds-to-minutes during an epoch build.** Root cause: the first pass made
  the *sleeps* interruptible but not the two longest operations. The Stratum
  handshake never consulted a stop signal, `::connect()` was a plain blocking
  call waiting out the OS SYN-retry schedule, and the epoch/light-cache and
  GPU DAG builds consulted nothing at all. All now check a shared cancellation
  signal; measured 11 ms to abort an epoch build and 327 ms to abort a connect
  to an unroutable address.

### Defects introduced by multi-GPU support

- **N1 — on a rig of identical cards, a GPU recovering from a crash re-attached
  to another card's device.** Symptom: two miners driving one physical GPU,
  two multi-GB DAGs competing for the same VRAM (allocation failure, or
  duplicated work reported as two healthy cards). Root cause: recovery matched
  devices on backend + name + platform only, which are byte-identical for two
  cards of the same model, so it always returned index 0. Now matches
  enumeration indices first, refuses any device another dispatcher is driving,
  and fails loudly rather than falling back to the first device.
- **N2 — one failing card ended the whole session.** Symptom: on a rig, a
  single bad GPU cost the hashrate of every other one, potentially overnight.
  Root cause: any unrecoverable GPU error set the global stop flag. A failed
  card is now taken out of service (its status line reads `FAILED`), the
  others keep mining, the session only ends when the last card dies, and the
  exit code still reports that a failure occurred.
- **N3 — `cudaFree` was called without selecting the owning device.** Root
  cause: freeing a DAG belonging to device N from a thread whose current
  device is M worked only by unified-addressing accident, an assumption
  nothing guaranteed and which did not exist before multi-GPU. `CudaDag` now
  records its owning device and selects it before every free.
- **N4 — startup built and discarded one epoch-0 light cache per GPU, twice
  over.** Root cause: `miner.set_epoch(build_epoch_context(0))` always
  evaluates its argument, even when `set_epoch` returns immediately. Built
  once per path and passed by reference — the exact cost the first pass's R2
  fix existed to remove.

### Incomplete fixes from the first pass

- **C4-bis — a hostile pool could still force a multi-minute epoch rebuild on
  every job.** Root cause: the absolute height bounds allowed height
  19,999,999 (epoch 2666, ~349 MiB of light cache), and varying the height job
  to job forced a rebuild each time. Added a session-relative bound: the first
  accepted job anchors a reference and later jobs must stay within 4 epochs of
  it.
- **S3-bis — a pool could still inject terminal control sequences via a
  malformed JSON line.** Root cause: `nlohmann`'s parse error message embeds a
  raw, unescaped excerpt of the offending input. Now sanitized; the file's
  other four `e.what()` sites were audited and carry only locally-built text.
- **S6-bis — documentation only, no code change.** The socket generation
  counter's safety argument now states its precondition explicitly: it holds
  because this process opens one socket at a time, and must be revisited if
  simultaneous Stratum connections are ever added.

## [Unreleased] — `fix/code-review-findings`

Fixes from a 30-finding code-review audit, addressed in the mandated order
CRITICAL → SECURITY → FUNCTIONAL BUGS → RELIABILITY → MINOR. No consensus-critical
hash/crypto constants were modified. See the accompanying final audit report for
per-item verification status.

### CRITICAL

- **C1** — Fixed an out-of-bounds write in the CUDA DAG-generation kernel: the last
  dispatch chunk's thread count doesn't evenly divide the actual node count, so
  excess threads could write past the device buffer. Added an in-kernel bounds
  guard (`if (node_index >= total_nodes) return;`), mirroring the existing OpenCL
  guard.
- **C2** — Fixed the DAG builder briefly holding two full DAGs (old + new) resident
  in GPU memory during every epoch change, on both backends. The old DAG is now
  explicitly released before the new one is built, instead of relying on
  move-assignment to free it only after the (multi-GB) new build completes.
- **C3** — An unresolvable job (pool glitch, or a legitimate job outside the
  epoch-resolution search range) used to disconnect and kill the whole mining
  session. All three mining loops now block and poll for a resolvable job
  instead, logging (rate-limited) rather than exiting.
- **C4** — A pool-supplied block height with no sane upper bound could trigger
  unbounded memory allocation and CPU time in the epoch/light-cache builder.
  Added two independent bounds: a network-boundary sanity check on height
  (per-algorithm), and an engine-level check on epoch number and light-cache size
  before any expensive computation begins.

### SECURITY

- **S1** — `config.json` was resolved relative to the current working directory,
  not the executable's own directory, so launching from a different directory
  could silently load the wrong (or no) config file. Now resolved from the
  executable's own path.
- **S2** — The AMD ADL driver DLL was loaded via a bare `LoadLibraryA`, following
  the default (hijackable) DLL search order. Now loaded via
  `LoadLibraryExA(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`, restricting the search to
  the system directory where the real driver DLL lives.
- **S3** — Pool-controlled strings (job IDs, error messages) were printed to the
  console unsanitized, allowing terminal control-sequence injection. All such
  strings are now passed through a sanitizer that escapes control bytes and caps
  length before display.
- **S4** — Hardened the TLS handshake: bounded the certificate chain verification
  depth, and now check the return values of the SNI and hostname-verification
  setup calls (a silent failure there could previously let a handshake report
  "verified" without ever actually checking the hostname).
- **S5** — Fixed a latent destruction-order issue where Winsock could be torn
  down (`WSACleanup`) before the socket/TLS state that depends on it, by
  reordering member declarations so C++'s reverse-declaration-order destruction
  guarantees the right sequence.
- **S6** — Fixed a TOCTOU race on the raw socket descriptor between a shutdown
  call and a concurrent reconnect, using a generation counter to detect (and
  retry against) a socket that was closed/reassigned mid-call.

### FUNCTIONAL BUGS

- **F1** — Fixed a nonce-space overlap in `--device both`: a GPU dispatcher and
  CPU worker threads could drift into each other's nonce range once a pool
  assigned a wide extranonce, wasting effort re-hashing the same nonces. Added
  wraparound bounds to keep each thread inside its own slice.
- **F2** — The CUDA Etchash search kernel could launch more threads than the
  requested batch size at non-100% `--intensity`, with no in-kernel guard
  (unlike the equivalent CUDA DAG/OpenCL code). Added the missing bounds check.
- **F3** — A pool echoing a non-integer `"id"` field during handshake could crash
  the subscribe/authorize loop with an uncaught JSON type error. Added the same
  type guard already used elsewhere for this field.
- **F4** — Accepted/rejected share counts were never tracked, so status output
  couldn't report them. Added atomic counters, bumped from the existing
  accept/reject branch in message handling.
- **F5** — An empty or malformed mining target silently became an all-zero (in
  practice unsatisfiable) boundary with no warning, wasting all mining effort on
  that job. Added an explicit all-zero check, treated as a malformed field.
- **F6** — `difficulty_to_target()` truncated instead of saturating for
  extremely low difficulties, silently producing a wrong target. Added a
  saturation guard symmetric to the existing high-difficulty one.
- **F7** — Extranonce bits and prefix were read via two separate, individually
  locked accessors, allowing a torn read if a mid-session extranonce
  reassignment landed between them. Replaced with one combined, atomically
  consistent snapshot accessor.
- **F8** — The pool's `clean_jobs` flag was parsed but never acted on, so a
  "stop hashing the old job now" signal could go unnoticed for up to 255 nonces.
  Added a monotonic signal counter that worker loops check every iteration.
- **F9** — GPU crash recovery always reconnected to whichever device enumerated
  first, potentially a different physical GPU than the one that failed. Now
  re-matches the original device by backend/name/platform, falling back to the
  first enumerated device only if no match is found.

### RELIABILITY

- **R1** — Worst-case shutdown latency (~35s) came from two uninterruptible
  sleeps (GPU-recovery backoff, reconnect delay). Both now sleep in short,
  interruptible slices that check the stop flag between each.
- **R2** — Each GPU backend's `set_epoch()` independently rebuilt the (expensive)
  CPU-side epoch context internally, duplicating work `main.cpp` already did.
  `set_epoch()` now takes the already-built context directly; measured ~30-35%
  faster epoch switches on real hardware.
- **R3** — The TLS context (and the OS trust-store load it implies) was rebuilt
  on every single reconnect. It's now built once and reused for the connection
  object's lifetime.
- **R4** — Epoch resolution from a job's seed hash (an O(epoch) hash chain) was
  redundantly recomputed by every worker thread that noticed the same new job.
  Added a shared, memoized cache keyed by job sequence.
- **R5** — `--device gpu`/`both` only ever used the first enumerated GPU. Added
  real concurrent multi-GPU mining: a new `--gpu-devices` flag to select which
  detected GPUs to use (default: all), one dispatch thread per selected GPU,
  independent per-GPU epoch/period/throttle state and crash recovery, and
  aggregated per-GPU + combined status reporting and benchmarking.
- **R6** — The CUDA DAG kernel computed a dataset-item index as a 32-bit value,
  overflowing past epoch ~4170 (well within the supported epoch range) and
  silently corrupting the DAG from that point on. Widened the index arithmetic
  to 64 bits, matching the CPU reference's exact per-step bit-width semantics.

### MINOR

- **M1** — Documented and guarded (via a compile-time endianness assertion) the
  hash types' reliance on union-based type punning, a supported compiler
  extension rather than strict-standard behavior; a full elimination would
  require rewriting every access site across the codebase, not undertaken here.
- **M2** — A JSON field read via `operator[]` on a non-const object could insert
  a spurious null key as a side effect when the pool's response omitted it.
  Switched to the non-mutating accessor already used elsewhere in the same
  function.
- **M3** — A PCI-to-adapter lookup cache used by GPU hardware telemetry was an
  unguarded shared `static` container — safe with one GPU, but a genuine
  concurrent-mutation hazard now that multiple GPU dispatcher threads can query
  telemetry at once (R5). Added a mutex.
- **M4** — A flag's value that happened to look like another `--flag=value`
  (e.g. a password containing `=`) could be silently mis-split by the
  `--flag=value` expansion pass, corrupting both that value and the next
  argument. The expansion pass now tracks which token is an expected value and
  never re-interprets it as a flag.
- **M5** — `-h`/`--help` failed to show help if any other malformed argument
  appeared first on the command line, since the single left-to-right parsing
  loop returned on the first error it hit. `--help` is now checked up front,
  before any other validation, matching its own documented contract.
- **M6** — The pool-hashrate estimate returned exactly 0 for any job whose
  target was so small that even its leading 64 bits were all zero (a real,
  if rare, very-high-difficulty case), permanently pinning that reading at 0
  even while shares were being found. Generalized to scan for the boundary's
  actual leading nonzero byte.
- **M7** — A full GPU search-results buffer silently dropped candidates past its
  capacity with no indication to the operator. Added a one-time (per process)
  warning when this is detected.

### Other

- Fixed several stale comments/doc references left behind by the R5 refactor
  (a renamed benchmark function, a nonce-partitioning rationale comment that no
  longer matched the code).
