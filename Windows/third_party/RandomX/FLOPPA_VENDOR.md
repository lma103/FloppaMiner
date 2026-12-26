# Vendored RandomX

| Field | Value |
|---|---|
| Upstream | https://github.com/tevador/RandomX |
| Tag | `v1.2.3` (commit `12f2c2f`) |
| Archive | `https://api.github.com/repos/tevador/RandomX/tarball/v1.2.3` |
| Archive SHA-256 | `0b254da091f1b6fece4624db5cda7585d59e6dddc57d49c11fe6cac249ad5059` |
| Retrieved | 2026-09-13 |
| License | BSD-3-Clause (`LICENSE`, retained) |
| Local changes | none; only the upstream `.github/` CI directory was omitted |

## Why this version

Monero mainnet's highest hard fork in `src/hardforks/hardforks.cpp` is still
version 16 (height 2,689,608), and monerod v0.18.5.0 (2026-05-12) updated its
RandomX dependency to v1.2.2. v1.2.3 is the next release on the same v1 line.
The v2.0.x releases implement RandomX v2 behind `RANDOMX_FLAG_V2`; Monero has
not activated it, so it is deliberately not used here. Moving to v2 is a
separate, consensus-gated change.

## Build integration

The upstream `CMakeLists.txt` is not used. FloppaMiner's `CMakeLists.txt`
declares `floppa_randomx` from the same per-architecture source list. The only
file FloppaMiner compiles against the C API is `src/cpu/randomx_engine.cpp`.
Reference vectors in `test/randomx_engine_test.cpp` are copied from this
version's `src/tests/tests.cpp`.
