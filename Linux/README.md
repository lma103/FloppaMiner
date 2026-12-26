# FloppaMiner for Linux

The Linux version of FloppaMiner is the Windows miner (`../Windows/src`) built
for Linux: same engines, OpenCL and CUDA kernels, pool clients, CLI,
failover, thermal policy and benchmarks. Nothing is forked; the few
Linux-specific parts sit next to their Windows equivalents in
`Windows/src` (`*_posix.cpp`, `*_linux.cpp`) or behind `#if` guards, and the
Windows build is unchanged.

Two packages are produced from the same sources:

| | `.deb` (`Debian/out/`) | `.tar.xz` (`Universal/out/`) |
|---|---|---|
| For | Debian 12+, Ubuntu 22.04+ and derivatives (they ship `libssl3`) | any x86-64 distribution with glibc 2.27+ (Debian, Ubuntu, Fedora, RHEL/Alma/Rocky 8+, Arch, openSUSE, ...) |
| Installs to | `/usr/bin/floppaminer`, docs and examples in `/usr/share/doc/floppaminer/` | wherever you extract it |
| Needs at start | glibc, `libstdc++6`, `libgcc-s1`, `libssl3` (declared, installed by apt) | glibc only |
| OpenSSL | the system `libssl3`, updated by apt | 3.5.9 (LTS) linked into the binary |
| Optional at run time | `libOpenCL.so.1` (Recommends: `ocl-icd-libopencl1`), `libcuda.so.1` | the same |

Both contain one binary with **both GPU backends**, like the Windows
release: OpenCL for AMD (and Intel/NVIDIA OpenCL) and CUDA for NVIDIA.

**Architectures.** The table above is the x86-64 (`amd64`) release. The same
sources also build natively for **ARM64** (`aarch64`, `arm64`):
`floppaminer_VERSION_arm64.deb`, built by `build_arm64.sh` against glibc 2.35
so that it runs on Ubuntu 22.04 and newer (including 24.04 on the Nintendo
Switch), Debian 12 and newer and Kali. The ARM64 build has OpenCL (loaded at
run time) but no CUDA backend. See [Linux ARM64](#linux-arm64-aarch64) for what
differs, the Nintendo Switch notes and exactly what was tested.

## GPU support and run-time libraries

* **AMD** uses OpenCL through the system ICD loader `libOpenCL.so.1`, with any
  of the usual AMD OpenCL drivers: ROCm (ROCm-OpenCL), AMDGPU-PRO, or Mesa
  rusticl. Rusticl exposes radeonsi GPUs only when asked:

  ```sh
  RUSTICL_ENABLE=radeonsi floppaminer --list-devices
  ```

* **NVIDIA** uses CUDA. The CUDA runtime and NVRTC are inside the binary; only
  the driver library `libcuda.so.1` comes from the system. KawPow and FiroPoW
  compile their per-period kernel with NVRTC and hand PTX to the driver, so the
  driver must support CUDA 12.4 (driver 550 or newer). NVIDIA OpenCL also works,
  but NVIDIA caps one OpenCL allocation to a quarter of the VRAM, so the large
  DAGs and datasets usually do not fit there: use CUDA on NVIDIA.
* `--backend auto` (default) prefers CUDA for a GPU that is also visible through
  OpenCL (matched by PCI address); `--backend cuda` and `--backend opencl`
  never fall back silently.
* `libOpenCL.so.1` and `libcuda.so.1` are opened with `dlopen()` at startup,
  never linked. A machine without NVIDIA starts and mines with OpenCL, a
  machine without OpenCL starts and mines with CUDA, and a machine without any
  GPU library starts and mines on the CPU. `--list-devices` prints a note naming
  the missing library.
* `--hwinfo` GPU telemetry and the GPU thermal limits (`--temp-limit*`) read the
  amdgpu `hwmon` files in `/sys` (read-only). NVIDIA GPUs have no telemetry
  here, so no automatic thermal throttling: watch `nvidia-smi` yourself.

## Install

### .deb

```sh
sudo apt install ./floppaminer_0.2.0-1_amd64.deb
```

`apt` installs the declared dependencies. For GPUs also install a driver:
`nvidia-driver` (NVIDIA, CUDA) or an AMD OpenCL driver such as
`mesa-opencl-icd` (rusticl) or ROCm.

The package also installs the desktop interface. Open the application menu
(KDE, GNOME, Xfce, ...), type `FloppaMiner` and start it like any other
application: no terminal is needed. It is the same program as the
command `floppaminer-gui`, which starts the engine `floppaminer` installed
next to it, and keeps its settings in `~/.config/floppaminer/gui`.

### .tar.xz

```sh
tar -xJf floppaminer-0.2.0-linux-x86_64.tar.xz
cd floppaminer-0.2.0-linux-x86_64
./run.sh
```

`./run.sh` with no argument lists the CPU and GPUs; with arguments it runs
`floppaminer` with them.

## Usage

```sh
floppaminer --list-algorithms
floppaminer --list-devices
floppaminer --benchmark kawpow --intensity 100
floppaminer --benchmark-all
floppaminer --benchmark randomx --device cpu --cpu-mode full --cpu-affinity physical
floppaminer -a kawpow -o stratum+ssl://<pool>:<port> -u <wallet>.<worker> -p x
```

Ready-made launchers for every supported coin, single and dual (GPU + CPU),
are in `examples/` (`/usr/share/doc/floppaminer/examples/` for the `.deb`).
They are the Linux equivalents of the Windows `.bat` launchers, with the same
pools and arguments, and refuse to start until every `YOUR_*` placeholder at
their top is edited:

```sh
cp /usr/share/doc/floppaminer/examples/single/mine_rvn.sh ~/
nano ~/mine_rvn.sh
sh ~/mine_rvn.sh
```

`config.json`: a file next to the binary wins (portable `.tar.xz`); otherwise
`$XDG_CONFIG_HOME/floppaminer/config.json` (by default
`~/.config/floppaminer/config.json`), or any file given with `--config`. The
CPU auto-tuning cache (`--cpu-tune`) is `$XDG_CACHE_HOME/floppaminer/cpu-tuning.json`.

## Linux equivalents of the Windows optimisations

| Windows | Linux |
|---|---|
| `SetThreadAffinityMask` (`--cpu-affinity`, `--cpu-tune`) | `pthread_setaffinity_np`, with the usable CPUs from `sched_getaffinity` and the topology from `/sys/devices/system/cpu` |
| below-normal priority of the CPU mining threads (all modes) | `setpriority` (nice +5) per worker thread |
| `VirtualAlloc` large pages for RandomX | hugetlb if `vm.nr_hugepages` already reserves pages; otherwise `madvise(MADV_HUGEPAGE)` when transparent huge pages are allowed (`always` or `madvise`). System settings are never changed |
| RandomX JIT W^X, hardware AES, AVX2 Argon2 | the same code (`mmap`/`mprotect`) |
| `%LOCALAPPDATA%` tuning cache | `$XDG_CACHE_HOME` |
| statically linked OpenCL ICD loader, delay-loaded `nvcuda.dll` and NVRTC | `dlopen("libOpenCL.so.1")`, `dlopen("libcuda.so.1")`, NVRTC linked statically |
| Windows root store for TLS | OpenSSL default paths, then the distribution CA bundle |
| ADL telemetry | amdgpu `hwmon` (read-only) |

LTO, the GPU batch and intensity policy, the parallel DAG build and the nonce
partitioning between GPUs are the same code.

## Build

The packages are built in the `manylinux_2_28` container (AlmaLinux 8,
glibc 2.28, GCC 14) so that they run on old and new distributions alike:

```sh
FLOPPA_OPENSSL_TARBALL=/path/to/openssl-3.5.9.tar.gz \
FLOPPA_CUDA_HOME=/path/to/cuda-12.4 \
./build.sh test deb universal
FLOPPA_CUDA_EULA=/path/to/cuda-12.4/EULA.txt Debian/package_deb.sh
FLOPPA_CUDA_EULA=/path/to/cuda-12.4/EULA.txt Universal/package_universal.sh
```

* `build.sh` needs podman or docker and the host's perl (it runs OpenSSL's
  `Configure` on the host; the container image lacks `IPC::Cmd`).
* Without `FLOPPA_CUDA_HOME` the CUDA backend is left out.
* CUDA 12.4 officially supports GCC up to 13; the build passes
  `-allow-unsupported-compiler -D_GLIBCXX_DO_NOT_USE_BUILTIN_TRAITS -U__BFLT16_DIG__`
  so that `cudafe++` accepts GCC 14's libstdc++. These only change compile-time
  traits; every CUDA kernel was then checked on hardware (below).
* Flavors: `test` (tests and test-only seams on, for `ctest`), `deb` (system
  OpenSSL and libstdc++), `universal` (OpenSSL, libstdc++ and libgcc static).
* A native build also works (`cmake -S ../Windows -B build && cmake --build build`)
  with the system GCC or Clang. Two limits seen on a glibc 2.43 host: CUDA 12.4's
  headers conflict with glibc 2.41+ (`rsqrtf`), fixed in CUDA 12.9; and Clang
  with LTO needs `ld.lld` (`-DCMAKE_LINKER_TYPE=LLD`) or `-DFLOPPA_IPO=OFF`.

Linux-only checks: `tests/linux_examples_test.py --miner <floppaminer>` (the
launchers match the Windows ones and pass `--validate-config`) and
`tests/runtime_isolation_test.sh <floppaminer>` (starts, lists devices and
benchmarks the CPU with `libcuda` and/or `libOpenCL` hidden, using an
unprivileged mount namespace).

## Linux ARM64 (aarch64)

The ARM64 build is the same source tree compiled for AArch64. Nothing is
forked: the architecture-specific code sits behind `#if` guards in
`Windows/src`, every hardware path has a portable fallback next to it, and the
CPU features are read at run time (`getauxval(AT_HWCAP)`), never assumed.

| Algorithm | Code used on ARM64 |
|---|---|
| RandomX `rx/0` (XMR, ZEPH) | AArch64 JIT and the ARMv8 AES instructions when the CPU reports AES, the interpreter and software AES otherwise |
| VerusHash 2.2 (VRSC) | AES + PMULL path, compared with the portable code before it is allowed to run; portable code otherwise |
| SHA-256d (BTC) | ARMv8 SHA2 instructions (two interleaved lanes); portable code otherwise |
| Yespower and Yescrypt families, Scrypt, Argon2d, XelisHash, KHeavyHash, Alephium, Ethash family (CPU) | portable C++, identical results on every architecture |
| GPU algorithms (KawPow, Etchash, FiroPoW, Autolykos v2, FishHash, NexaPoW, ...) | OpenCL through `libOpenCL.so.1` when an ARM64 driver provides it; there is no CUDA backend in the ARM64 build. Without a GPU runtime the miner starts and mines on the CPU |

Defaults for small, passively cooled devices (all of them can be overridden):

* **Threads.** `--cpu-reserve-threads` still leaves 2 logical CPUs free, so a
  4-core device starts one worker; pass `--cpu-threads 2` or `3` for more.
* **Memory.** `--cpu-mode auto` stays on RandomX light mode (256 MiB) when the
  free memory, minus a fifth of the RAM, cannot hold the 2336 MiB full dataset;
  a 4 GB device lands there. `--cpu-mode full` still forces it.
* **Temperature.** `--cpu-temp-limit auto` is 90 degrees C on ARM64 systems with
  8 or fewer logical CPUs: the miner reads the CPU thermal zones under `/sys`
  (read-only, every 5 s) and stops cleanly when the hottest one reaches it.
  `--cpu-temp-limit 0` turns it off; Ctrl-C always stops the miner.
* **Huge pages.** `madvise(MADV_HUGEPAGE)` only when transparent huge pages
  are enabled; nothing in the system is changed.

### Nintendo Switch (V1, Erista) with Switchroot Ubuntu 24.04

The reference device is the Tegra X1 with four Cortex-A57 cores and 4 GB of
RAM shared with the GPU. The package is built against glibc 2.35, so it runs
on that Ubuntu. The Switch's Maxwell GPU is not used (no CUDA backend, no
OpenCL runtime on L4T): it is a CPU miner there.

```sh
sudo apt install ./floppaminer_0.2.0-2_arm64.deb
floppaminer --list-devices
floppaminer --benchmark verushash --device cpu --cpu-threads 2
floppaminer -a randomx -o stratum+ssl://<pool>:<port> -u <wallet>.<worker> -p x --device cpu --cpu-threads 3
```

`--list-devices` prints the core types, which CPU features the kernel exposes
(`NEON`, `AES`, `PMULL`, `SHA1`, `SHA2`, `CRC32`), the memory and the device
model. Start with 2 threads and watch the temperature while it runs.

### Build for ARM64

On the device (or any ARM64 Linux), with the distribution's compiler:

```sh
sudo apt install build-essential cmake libssl-dev
cmake -S Windows -B build -DCMAKE_BUILD_TYPE=Release -DFLOPPA_BUILD_TESTS=OFF
cmake --build build -j2
```

`-j2` keeps a 4 GB device from running out of memory in the linker. The GUI
builds the same way with `./build_gui.sh` (X11 development files needed).

Cross-compiling from x86-64 Debian or Ubuntu: `scripts/setup_build_chroot.sh`
(as root) creates an Ubuntu 22.04 chroot with the amd64 and arm64 toolchains.
Inside it run `build_arm64.sh`; running the tests on the host through
`qemu-aarch64` needs `FLOPPA_QEMU_SYSROOT`, the chroot's root as seen from
the host:

```sh
FLOPPA_QEMU_SYSROOT=/path/to/chroot ./build_arm64.sh test deb
ctest --test-dir build/arm64-test
Debian/package_deb.sh build/arm64-deb
```

`build_arm64.sh` also takes `gui` and, with `FLOPPA_OPENSSL_TARBALL`,
`universal`. `Debian/package_deb.sh` reads the architecture from the ELF header
of the binary it packages, so a package can never claim an architecture it
does not contain.

### What was tested on ARM64

Everything below ran under `qemu-aarch64` (qemu-user 10.2 on an x86-64 PC)
against an Ubuntu 22.04 arm64 userland, **not on ARM hardware** and not on a
Nintendo Switch: the 80 tests of the suite (RandomX full dataset included, with
the AArch64 JIT and hardware AES; the ARMv8 VerusHash and SHA-256d paths against
the portable code), the GUI core test, and the generated `.deb` and `.tar.xz`.
Emulated speed says nothing about the CPU, so no ARM64 hashrate is reported.
Not covered: real Cortex-A57 behaviour (cryptography flags of the Tegra X1
kernel, huge pages, thermal zones, `/proc/cpuinfo`), OpenCL on ARM64 and the
GUI on a display.

## What is tested

Results of the session of 2026-10-09 on one machine (AMD Ryzen 7 4800H,
GeForce GTX 1660 Ti with driver 550.163.01, Radeon Vega 7 through Mesa
rusticl):

* **CUDA, HARDWARE TESTED (GTX 1660 Ti, sm_75):** KawPow, Etchash, FiroPoW,
  Autolykos v2, FishHash and NexaPoW kernels return the hashes of the CPU
  reference. The current FiroPoW DAG (about 6.7 GiB) does not fit in 6 GiB of
  VRAM.
* **OpenCL on AMD, HARDWARE TESTED (Radeon Vega 7, rusticl):** Etchash,
  KawPow, FiroPoW and NexaPoW tests pass. The Autolykos table and the FishHash
  dataset exceed the iGPU's largest allocation.
* **OpenCL on NVIDIA:** a single allocation is capped at about a quarter of the
  VRAM, so the large DAGs, tables and datasets do not fit; CUDA is used on
  NVIDIA instead.
* **Not tested:** AMD discrete GPUs on Linux (only the Vega 7 iGPU through
  rusticl was available), and Pascal or older NVIDIA boards, which this build
  does not select for CUDA.

The per-test results and the benchmarks are in
`Windows/docs/session/LINUX_SESSION_2026-10-09.md` of the source tree.
