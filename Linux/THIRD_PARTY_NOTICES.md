# Third-party notices (Linux packages)

The Linux `.deb` and `.tar.xz` packages are built from the same sources as the
Windows release (`Windows/src`, `Windows/third_party`). The full license texts
are in `LICENSES/` of the `.tar.xz` and in
`/usr/share/doc/floppaminer/LICENSES/` of the `.deb`.

| Component | Version / source | License | How it is used on Linux |
|---|---|---|---|
| RandomX | tevador/RandomX v1.2.3, vendored unmodified in `third_party/RandomX` | BSD 3-Clause, Copyright (c) 2018-2019 tevador; Copyright (c) 2014-2019 The Monero Project | compiled into the executable (Monero `rx/0` CPU engine) |
| JSON for Modern C++ | nlohmann/json 3.11.3, `third_party/nlohmann/json.hpp` | MIT, Copyright (c) 2013-2023 Niels Lohmann | header compiled into the executable |
| OpenCL Headers | KhronosGroup/OpenCL-Headers, `third_party/OpenCL-Headers` | Apache License 2.0 | headers used at build time by the OpenCL backend |
| NVIDIA CUDA runtime and NVRTC (static) | CUDA Toolkit 12.4.1 (`libcudart_static.a`, `libnvrtc_static.a`, `libnvrtc-builtins_static.a`, `libnvptxcompiler_static.a`) | NVIDIA CUDA Toolkit End User License Agreement; the CUDA runtime, NVRTC and the PTX compiler static libraries are listed as redistributable in its Attachment A | CUDA builds only: linked into the executable |
| GCC runtime (`libstdc++`, `libgcc`) | GCC 14 (`gcc-toolset-14` of the `manylinux_2_28` build image) | GPL v3 with the GCC Runtime Library Exception, which allows this use | `.tar.xz`: linked statically; `.deb`: the system `libstdc++6` and `libgcc-s1` are used |
| OpenSSL | 3.5.9 (LTS) source release, built in the `manylinux_2_28` image | Apache License 2.0 | `.tar.xz`: `libssl`/`libcrypto` linked statically; `.deb`: the system `libssl3` is used and no OpenSSL code is shipped |
| VerusHash 2.2 algorithm (reimplemented) | `src/crypto/verushash.cpp`, written from VerusCoin/VerusCoin `src/crypto` (MIT, Copyright (c) 2018-2025 The VerusCoin developers, Michael Toutonghi) and verus_clhash_portable.cpp (Apache License 2.0, Copyright (c) 2018 Michael Toutonghi; CLHash (c) 2017-2018 Daniel Lemire and Owen Kaser) | MIT and Apache License 2.0 terms for the parts derived from those files | compiled into the executable (VRSC CPU engine); no source file is copied verbatim |
| libsecp256k1 (ported into the NexaPoW kernels) | bitcoin-core/secp256k1 `src/field_10x26_impl.h` and `src/group_impl.h` | MIT, Copyright (c) 2013 Pieter Wuille | translated into the OpenCL and CUDA NexaPoW kernels; no file is copied verbatim |
| Algorithms implemented from their specifications | Autolykos v2, FishHash, BeamHash III, NexaPoW and Echelon, BLAKE3, BLAKE2b, SHA-256, Keccak | the algorithms are specifications, not code taken from those projects | original implementations checked against each project's published vectors |

Not part of the packages, loaded from the system at run time if present:

* `libOpenCL.so.1`, the OpenCL ICD loader (for example `ocl-icd-libopencl1`),
  and the vendor OpenCL drivers it finds in `/etc/OpenCL/vendors`. The Khronos
  ICD loader that the Windows build links statically is not used on Linux.
* `libcuda.so.1`, the NVIDIA driver.
* The amdgpu `hwmon` files in `/sys`, read (never written) for `--hwinfo`.

The AMD Display Library (ADL) SDK is Windows-only and is not compiled into the
Linux binaries.

This file lists third-party terms only. The FloppaMiner source tree has no
license file of its own; its owner decides its license.
