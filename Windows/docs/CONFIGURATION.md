# Configuration contract

CLI overrides JSON defaults. The first CLI `--url` replaces configured pools;
subsequent URLs add failovers. Pool endpoints are tried in the order given. A session moves
to the next endpoint after three consecutive failed reconnects, after a pool
floods it with messages, or when a connected pool delivers no new job for 30
minutes although the connection stays alive (answers and target updates do not
count; a totally silent connection is already dropped after 180 s, or after 600 s
for the Ergo, Iron Fish and Nexa dialects, whose pools speak only when a new
block arrives). After 10
minutes on a backup endpoint the session tries the first endpoint again; if
that attempt fails it returns to the backup immediately and waits twice as long
before the next try, up to 60 minutes. These checks run between socket reads,
so on a pool that sends nothing at all they can lag by up to the 20 s read
timeout. Value-taking options accept both `--name=value`
and `--name value`. Boolean CLI switches stand alone, for example `--tls`;
`--tls=true` and `--tls=false` are not supported.
Repeated `--config` uses the last explicit path; a password resembling that
flag cannot select a file. A missing optional default config uses defaults.
An explicitly named missing file or any unreadable config prevents mining. Malformed
JSON, unknown algorithms/devices/backends or structural-limit violations set
an error that prevents mining. Invalid bounded numeric JSON fields warn and
retain their default; fractional and overflowing values are never narrowed.
Unknown JSON keys are ignored. A non-array `pools` value is rejected, including
when `pool_url` is also present. JSON enum strings use the lowercase spellings in the table.

Scope below describes current behavior. One process can run two independent
sessions: the main session (on the GPU when a CPU session is defined) and a
CPU session defined by `--cpu-algo`, each with its own algorithm, pools,
wallet, job, statistics and failover. Independent per-device JSON objects are
not implemented.

| Option | JSON key | Type / default | Bounds / validation | Actual scope |
|---|---|---|---|---|
| `--algo`, `-a` | `algo` | enum / `kawpow` | registered `kawpow`, `firopow`, `etchash`, `randomx` (alias `rx/0`; only in builds with the RandomX engine), `verushash` (alias `verus`), and, in builds with a GPU backend, `autolykos2` (alias `autolykos`), `fishhash` and `nexapow`. `--list-algorithms` prints what this build has | main session |
| `--device` | `device` | enum / `gpu` | `gpu`, `cpu`, `both`; checked against the algorithm's capabilities (`randomx` and `verushash`: `cpu` only; `autolykos2`, `fishhash` and `nexapow`: `gpu` only, their CPU references verify candidates but do not mine) | main session |
| `--gpu-algo`, `--gpu-url`, `--gpu-user`, `--gpu-pass`, `--gpu-intensity`, `--gpu-backend` | — | same as `-a`, `-o`, `-u`, `-p`, `--intensity`, `--backend` | require `--device gpu`; mixing them with the plain spellings (`-a`, `-o`, `-u`, `-p`, `--intensity`) in one command is an error; `--backend` itself stays usable with either spelling | main (GPU) session |
| `--cpu-algo` | `cpu_algo` | enum / unset | a registered algorithm with a CPU implementation; requires the main session on `--device gpu`; not with `--benchmark*` or `--solo` | CPU session |
| `--cpu-url` | `cpu_pools` | repeatable string / empty | required with `--cpu-algo`; same URL and TLS rules as `--url`; the first CLI value replaces `cpu_pools` | CPU session failover |
| `--cpu-user` | `cpu_wallet` | string / empty | required with `--cpu-algo`, ≤256 bytes | CPU session |
| `--cpu-pass` | `cpu_password` | string / `x` | ≤256 bytes; wiped from memory at exit | CPU session |
| `--backend` | `backend` | enum / `auto` | `auto`, `cuda`, `opencl`; explicit choice does not fall back | GPU backend |
| `--gpu-devices` | `gpu_devices` | string / `all` | `all` or distinct detected numeric indices; checked at discovery | selected GPU workers |
| `--url`, `-o` | `pools`, legacy `pool_url` | repeatable string / empty | 1–64 endpoints for pool mining, URL ≤2048 bytes, TCP/TLS scheme, port 1–65535, no credentials/path/control chars | session failover |
| `--user`, `-u` | `wallet` | string / empty | required for pool mining, ≤256 bytes | session |
| `--pass`, `-p` | `password` | string / `x` | ≤256 bytes; treated as opaque value | session |
| `--tls` | `tls` | boolean / false | also enabled by `stratum+ssl://`, `stratum+tls://` or port443; requires compiled TLS | transport |
| `--tls-client-cert` | — | PEM path / empty | requires matching key option | global TLS identity |
| `--tls-client-key` | — | PEM path / empty | requires matching certificate option | global TLS identity |
| `--solo` | `solo` | node URL / empty | Etchash only; excludes pool URLs and wallet; HTTP(S) parser validates endpoint | session protocol |
| `--intensity` | `intensity` | integer /80 | 1–100; CPU auto threads are (logical CPUs − reserve) × intensity / 100. In a dual command (`--cpu-algo`) the CPU session has no intensity of its own and uses this one, so `--gpu-intensity 50` also halves its automatic thread count (5 on a 12-thread CPU with the default reserve; 8 at the default 80, 10 at 100). Set `--cpu-threads` to decouple them | GPU workload / CPU scheduling |
| `--cpu-mode` | `cpu_mode` | enum / `auto` | `auto`, `light`, `full`; `auto` is full memory for `randomx` when `--cpu-memory-limit` is at least 2336 MiB and the free memory of the system, minus a safety margin of one fifth of the RAM (at least 768 MiB, at most 2048 MiB), is too, light otherwise (Ethash family: light, as before); an explicit `full` is never overridden | CPU dataset strategy, per session |
| `--cpu-threads` | `cpu_threads` | integer or `auto` / `auto` | 1–1024, runtime clamp to usable CPUs minus reserve | CPU workers |
| `--cpu-reserve-threads` | `cpu_reserve_threads` | integer /2 | 0–1024; at least one mining worker remains on small systems | CPU scheduling |
| `--cpu-affinity` | `cpu_affinity` | enum / `none` | `none` (OS scheduling), `physical` (one worker per physical core first, then SMT siblings), `all` (siblings kept adjacent); processor group 0 only, a failed pin is logged and the worker continues unpinned | RandomX CPU workers |
| `--cpu-tune` | `cpu_tune` | enum / `off` | `off`, `performance` (highest hashrate), `balanced` (fewest threads within 95% of the best), `efficiency` (highest hashrate per thread); RandomX only; excludes `--cpu-threads` and `--cpu-affinity`. The first run measures thread counts × affinity on the local CPU (a 20 s settle, then about 8 s per configuration) and stores the choice in `%LOCALAPPDATA%\FloppaMiner\cpu-tuning.json` (XDG cache elsewhere), keyed by miner version, CPU identity, dataset mode and tuning mode; later runs reuse it. `--benchmark randomx --device cpu --cpu-tune MODE` always measures again. The CPU session of a dual-mining process never measures: without a stored result it uses automatic threads and says so. No power or temperature is measured, so `efficiency` is per thread, not per watt | RandomX CPU workers |
| `--cpu-memory-limit` | `cpu_memory_limit` | integer MiB /4096 | 64–1048576, checked before full dataset allocation; excludes cache/OS overhead | CPU dataset |
| `--min-share-zero-bytes` | `min_share_zero_bytes` | integer /2 | 0–32; Bitcoin-style CPU algorithms only submit hashes with this many leading zero bytes, whatever difficulty the pool announces (yiimp-style pools reject anything above 2^240, even for a difficulty below 1); 0 submits every hash under the announced target, for a pool that honours fractional difficulty | Bitcoin-style CPU sessions |
| `--cpu-temp-limit` | `cpu_temp_limit` | `auto` or integer Celsius /`auto` | `auto` (90 on ARM64 systems with 8 or fewer logical CPUs, off elsewhere), 0 (off) or 1–125. Linux only: reads the CPU thermal zones and hwmon chips under `/sys` (read-only, polled every 5 s) and stops the miner cleanly when the hottest CPU sensor reaches the limit. Without a readable sensor it cannot be enforced and the miner says so at startup. Not used by benchmarks or GPU-only runs | CPU sessions |
| `--benchmark-only` | `benchmark_only` | boolean /false | bypasses network; uses selected algorithm | session |
| `--benchmark` | — | algorithm /unset | registered algorithm, enables local benchmark | session |
| `--benchmark-all` | — | boolean /false | all registered algorithms, sequentially | global benchmark |
| `--benchmark-runs` | `benchmark_runs` | integer /3 | 1–20 | benchmark |
| `--benchmark-seconds` | `benchmark_seconds` | integer seconds /5 | 1–300 per run | benchmark |
| `--benchmark-warmup` | `benchmark_warmup` | integer seconds /2 | 0–60; GPU always performs at least one setup dispatch | benchmark |
| `--temp-limit` | `temp_limit` | integer Celsius /85 | 30–125, unavailable sensors ignored | supported GPU sensors |
| `--temp-limit-hotspot` | `temp_limit_hotspot` | integer Celsius /100 | 30–125 | supported GPU sensors |
| `--temp-limit-mem` | `temp_limit_mem` | integer Celsius /105 | 30–125 | supported GPU sensors |
| `--temp-shutdown-margin` | `temp_shutdown_margin` | integer Celsius /8 | 1–40 | supported GPU sensors |
| `--hwinfo` | — | boolean /true | best effort AMD ADL; missing sensors explicitly reported; no disable switch | telemetry |
| `--errorping` | — | boolean /false | Windows alert sound, no-op elsewhere | global UI |
| `--config` | — | file path /beside executable | configuration is loaded before mining; CLI values override | global session |
| `--validate-config` | — | boolean /false | parses then exits before hardware/network initialization; does not validate GPU indices, TLS availability/certificate files or pool acceptance | inspection |
| `--list-algorithms` | — | boolean /false | lists registered implementations then exits | inspection |
| `--list-devices` | — | boolean /false | reads CPU/GPU identity, does not mine | inspection |
| `--help`, `-h` | — | boolean /false | a flag used as an option value does not trigger help | inspection |

CLI input is bounded to 4096 arguments including the executable name, 16 KiB
per option/value argument and 1 MiB total option/value bytes. Configuration
JSON is bounded before DOM construction: 1 MiB, depth 32, 4096 structural
tokens and 16 KiB raw string length. The logging wrapper's `--max-bytes`
range is 1024–1073741824 (default 10485760), and `--backups` is 0–20
(default 3); its scope is that child process's redirected output.
