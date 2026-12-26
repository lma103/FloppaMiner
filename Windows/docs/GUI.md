# FloppaMiner desktop GUI

`floppaminer-gui` is a graphical front end for the FloppaMiner engine on
**Windows and Linux**. It is a separate program: it starts `floppaminer` as a
child process, with a structured argument list, reads its output and shows it.
It contains no mining code, the engine is unchanged, and the command line, the
`.bat` launchers of the source tree and the Linux `.sh` launchers keep working
exactly as before. The Windows release package ships this GUI and no `.bat`
launchers.
Android is not part of it.

```
GUI (FLTK pages) -> core: configuration, profiles, controller, parser -> floppaminer (unchanged)
```

## Toolkit: FLTK 1.4.5

| Candidate | Verdict |
|---|---|
| **FLTK 1.4.5** (chosen) | C++, builds with the repository's CMake, links statically with the static CRT, no run-time DLL on Windows, one UI code base for Windows and Linux, about 18 MiB resident in the measurements below |
| Win32 + GTK | Smallest on Windows but two complete UIs to maintain; GTK adds 40-60 MiB |
| Dear ImGui | Needs a GPU renderer and redraws continuously, which competes with the miner |
| Qt / Electron | Far heavier than the miner's own footprint |

FLTK 1.4.5 (LGPL 2 with the static-linking exception) is vendored, trimmed, in
`third_party/FLTK` (source tarball `fltk-1.4.5-source.tar.gz`, SHA-256
`eede1fb2b8e9c2e581e77082e15252145855c79aad30070ee3b24aabe2f926f1`, checked
against the published `sha256sums.txt`). The X11 backend is used on Linux; no
Wayland-only or Pango dependency.

## What it does

* **Simple mode** is one page, in the same spirit as the Android app. The
  sidebar has Mining, Tester and Settings. On Mining you pick what to mine with
  (GPU, CPU, or GPU + CPU with a different coin on each), then for each coin the
  coin itself, the wallet address (labelled with the coin, for example "Wallet
  (RVN)"), the pool and the intensity, each side with its own slider. Start
  mining stays greyed out, with the reason next to it, until every wallet is
  filled in and valid. While mining, the page switches to Stop mining, the live
  hashrate, shares and connection of each session, one line of sensors per
  device and the last log lines. The GPU line shows the temperature, hotspot,
  memory temperature, power and core and memory clocks that the engine reports
  for AMD cards (N/A for other hardware). The CPU line shows the threads the
  engine announced at start, the miner's CPU load and, where the system exposes
  them, the CPU temperature and power. A
  setup made in Advanced mode that Simple cannot express (CPU + GPU on one coin)
  is kept untouched and flagged until you pick a mode. Hardware and Profiles stay
  reachable from Settings > More tools.
* **Tester** (both modes): measures this PC with the engine's own local
  `--benchmark` (no pool, no wallet) for every algorithm the graphics card and the
  processor can run, one after the other. "What to test" chooses GPU + CPU, GPU
  only or CPU only, and Quick or Thorough sets how long each algorithm is
  measured. It shows the test number, a progress bar and an estimated time left
  that is re-learned from the tests already finished (some algorithms spend a
  long time preparing memory, so the estimate can grow). The results are ranked
  by estimated earnings, not by raw speed: speeds of different algorithms cannot
  be compared, and a slower algorithm can pay more. Earnings are shown in US
  dollars per day (and satoshi) before pool fees and electricity, from public
  data downloaded only when a test starts with the option ticked: WhatToMine's
  coin list for the GPU coins (block reward, network hashrate, price in BTC;
  stale and non-BTC entries are ignored), moneroblocks.info for the Monero
  network and CoinGecko for the prices (BTC to USD, XMR to BTC). If a source
  fails the coins that depend on it are not rated and the note says so; without
  the CoinGecko rate amounts stay in satoshi. Zephyr and Verus have no source
  yet: they are measured but marked "no earnings data" and never recommended.
  "Use this setup" copies the best coin per tested device into the Mining page.
  The test refuses to start while mining and mining refuses to start during a
  test.
* **Advanced mode**: every setting the engine supports: algorithm, mode (GPU,
  CPU, CPU + GPU on one coin, Dual with two coins), coin preset, backend, GPU device
  list, intensity, pool list with failover order, worker name, pool password and
  login format, CPU threads / reserved threads / memory mode / memory limit /
  affinity / auto-tuning, GPU temperature limits, TLS and client certificate,
  solo Etchash, the Windows alert sound, and a read-only command preview.
  Switching modes never discards settings.
* **Home** (the dashboard, Advanced mode): status line, hashrate, accepted
  shares, uptime, pool connection and the hashrate history chart, plus average
  and peak hashrate, rejected shares, share difficulty, last accepted
  share, reconnection attempts, worker state, CPU use, miner CPU and memory, GPU
  temperatures, power and fan (AMD), device table, recent warnings. A value the
  engine does not provide is shown as `N/A` with a tooltip saying why; nothing
  is invented or estimated silently, and an empty chart draws no axis values.
* **Hardware**: engine location and build features, processor, graphics cards,
  algorithms the engine really supports, engine notes (for example a missing
  OpenCL runtime). Detection runs `floppaminer --list-algorithms` and
  `--list-devices`. If listing the cards takes longer than 8 seconds the page says
  so instead of claiming there is no card; use Redetect to try again. On Linux with
  Mesa rusticl (AMD), OpenCL cards only appear when the GUI itself is started with
  `RUSTICL_ENABLE=radeonsi`, the same variable the engine needs (see
  `Linux/README.md`).
* **Profiles**: save, load, rename, duplicate, delete. JSON, validated at load;
  invalid values are replaced by defaults with a visible message; a file from a
  newer format is refused with a clear message, never a crash.
* **Logs**: capped in memory, incremental, level filter, copy, save, optional
  rotating file.
* **Settings**: interface size (Automatic follows the Windows or desktop
  scaling; Ctrl+Plus / Ctrl+Minus also zoom), and in Advanced mode refresh
  interval, log size, engine location, log file, latency check and update
  options. Simple mode shows only the size, the tool shortcuts and the update
  opt-in; the engine location appears when the engine is not found.

The look follows the Android app on purpose: near-black background, flat
square-ish boxes, numbered steps, one green accent, no gradients, glow, icons or
big hero numbers.

The window is clamped to the work area of the screen it opens on (taskbar
excluded) at every scale, with a minimum of 920 x 600 where the screen allows.

Nothing mines until you press Start.

## Closing the window while mining

A dialog asks every time (the choice is never remembered):
**Stop Mining & Exit**, **Continue in Background**, **Cancel**.

* Windows: *Continue in Background* hides the window and leaves a
  notification-area icon (tooltip shows the hashrate; right-click: Show,
  Stop mining, Stop mining and exit). If the miner stops, the window comes back.
* Linux: FloppaMiner has no notification-area integration, so the dialog says so
  and the window is minimized to the taskbar instead (title shows the hashrate).
* The miner runs in a Windows job object with kill-on-close (`PR_SET_PDEATHSIG`
  on Linux): if the GUI is killed, the miner dies with it. There is no hidden
  mining.

## Updates

The component compares versions, parses a small JSON manifest
(`{"version": "...", "url": "https://..."}`) and shows a discreet banner. It
never downloads, runs or installs anything. **FloppaMiner has no official
release feed** (the repository is private), so the source URL is empty and the
check is off by default: nothing contacts the network. Set an `https://` source
in Settings if you publish one. No telemetry of any kind. The only other network
access of the GUI is the Tester's public data download described above (three
public hosts, plain GET requests, on request), and the optional TCP latency
check to your own pool.

## Configuration to engine mapping

The GUI passes arguments one by one (never through a shell), always with
`--config=<GUI-owned empty file>` so a stray `config.json` next to the engine
cannot change a run. Before starting it runs the engine itself with
`--validate-config` on the same arguments.

| GUI | Engine |
|---|---|
| Algorithm, mode | `--algo` (`--gpu-algo` + `--cpu-algo` in dual), `--device gpu|cpu|both` |
| Pools (first = primary) | repeated `--url` (`--gpu-url`, `--cpu-url`) |
| Wallet, worker, password | `--user` `wallet.worker` and `--pass`; Monero style: `--user wallet`, `--pass worker` |
| Intensity | `--intensity` (`--gpu-intensity`); for CPU coins with Auto threads it sets the thread share |
| Backend, GPU devices | `--backend`, `--gpu-devices` |
| CPU settings | `--cpu-threads`, `--cpu-reserve-threads`, `--cpu-mode`, `--cpu-memory-limit`, `--cpu-affinity`, `--cpu-tune` |
| Temperature limits | `--temp-limit`, `--temp-limit-hotspot`, `--temp-limit-mem`, `--temp-shutdown-margin` |
| TLS | `--tls`, `--tls-client-cert`, `--tls-client-key` |
| Solo | `--solo` (Etchash only) |
| Alert sound | `--errorping` (Windows) |

The coin and pool table is `src/gui/catalog.json`, embedded at build time and
checked against `scripts/generate_examples.py` by `gui_catalog_test`. Pools
and login conventions are those of the verified `.bat` launchers; a coin that
no pool has accepted (NexaPoW) is available only as an algorithm in Advanced
mode.

## Files

| | Windows | Linux |
|---|---|---|
| Settings, current configuration, profiles, GUI log | `%APPDATA%\FloppaMiner\gui\` | `$XDG_CONFIG_HOME/floppaminer/gui/` (`~/.config/floppaminer/gui/`) |
| Engine | next to the GUI (`floppaminer.exe`, or `FloppaMiner-no-tls.exe`) | next to the GUI (`floppaminer`) |

`FLOPPA_GUI_HOME` overrides the settings folder and `FLOPPA_MINER_PATH` the
engine location. The pool password is not saved unless you tick the box in
Advanced > Account. Wallet addresses are public and are saved (per coin).

## Build and run

Windows (Visual Studio 2022 or later, CMake 3.20+; same options as the engine):

```powershell
cmake -S . -B build -DFLOPPA_BUILD_GUI=ON -DFLOPPA_BUILD_TESTS=ON
cmake --build build --config Release --target floppaminer floppaminer_gui
build\Release\floppaminer-gui.exe
```

`package_release.ps1` builds the GUI and puts `FloppaMiner-GUI.exe`, `GUI.md`
and the FLTK license in the release folder next to the engine, without any
`.bat` launcher. `-NoGui` leaves the GUI out; the old `-WithGui` switch is still
accepted and changes nothing.

Linux (needs `libx11-dev libxft-dev libxext-dev libxinerama-dev libxcursor-dev
libxfixes-dev libxrender-dev libfontconfig-dev` and OpenSSL development files):

```sh
sh Linux/build_gui.sh          # builds engine + GUI in Linux/build/gui
Linux/build/gui/floppaminer-gui
sh Linux/build_gui.sh test     # also builds and runs the GUI tests
```

The GUI is opt-in (`FLOPPA_BUILD_GUI`, default OFF): engine-only builds are
untouched.

## Tests

| Test | What it proves |
|---|---|
| `gui_core_test` (212 checks) | text helpers, catalog, wallet and pool validation, argument builder for every mode, injection resistance, JSON round trips and corrupt input, saved solo credentials, profiles, settings, atomic file writes (previous file kept when a replace fails, private files on Linux), output parser on all status formats, log buffer, updater rules including loopback look-alikes, HTTP fetch over loopback, hardware parsing |
| `gui_controller_test` (45; 46 on Linux) | against a scripted engine: detection (including a card listing that times out or fails), start, stats, graceful stop (Ctrl+C helper on Windows, SIGINT on Linux), crash reported and not restarted, forced kill after the grace period, engine-side validation errors, missing engine, relative engine path, no inherited descriptors (Linux), a throwing output callback |
| `gui_tester_test` (83) | against the scripted engine and fixed market data: which algorithms are planned for a GPU, a CPU or both, the exact benchmark arguments (including the user's device selection, temperature limits and CPU memory settings), parsing of GPU and CPU benchmark lines (comma decimals, several GPUs, ANSI, and lines copied from the real engine), duration estimates, market, CoinGecko price and Monero network parsing, dollar conversion, ranking by earnings instead of speed, a full run with a failing job, prompt cancellation, a missing engine |
| `gui_engine_args_test` (59) | the **real** `floppaminer --validate-config` accepts what the GUI builds for all 9 coins in GPU / CPU / both modes, all 10 dual pairs, solo ETC and option sets, and rejects an unknown flag |
| `gui_tray_test` (18, Windows) | notification-area icon add / update / remove, click callbacks, a top-level window that can receive `TaskbarCreated`, the icon coming back after the shell lost it, showing twice without a second icon, and staying hidden after `hide()` |
| `gui_catalog_test` | `catalog.json` equals `scripts/generate_examples.py` |

The scripted engine (`gui_script_player`) prints text from `test/gui/scenarios`;
the executable itself carries no miner strings.
`floppaminer-gui --demo-fake-engine --dump-ui <folder>` is a development aid that
runs the whole GUI against it and writes a screenshot (PPM) of every page.
`--page <home|mining|hardware|profiles|logs|settings|tester>` opens a given page,
`--demo-tester` starts a test once the engine is detected (use it with the scripted
engine); with
`FLOPPA_GUI_HOME` pointing at a folder holding a `settings.json`
(`ui_mode`, `ui_scale_percent`, `window_w`, `window_h`) it reproduces any mode,
scale and window size for screenshots.

## Measured footprint

Measured here (Ryzen 5 5600X; Windows 11 and Ubuntu 26.04 under Xvfb), GUI
process only, 15 s window after 8 s of warm-up, one visible window, simulated
engine for the mining rows:

| | Windows working set | Windows private | CPU | Linux RSS | CPU |
|---|---|---|---|---|---|
| Idle | 23.9 MiB | 6.2 MiB | 0.10 % of one core | 16.9 MiB | 0.13 % |
| Dashboard while "mining" | 25.1 MiB | 6.5 MiB | 0.42 % | 17.2 MiB | 0.20 % |

The hashrate impact of the GUI was not measured (no real mining run was started
here); the GUI never touches the miner's threads.

## What is and is not verified

| | Windows | Linux |
|---|---|---|
| Compiles | YES (MSVC 19.51, Release) | YES (GCC, Ubuntu 26.04 in WSL) |
| Unit and controller tests | PASSED | PASSED |
| Real engine detection and argument acceptance | PASSED | PASSED (Linux engine built by `Linux/build_gui.sh test`; no GPU runtime in that environment) |
| GUI started, every page rendered, stop and close flows | YES (scripted: close dialog, Esc, background, stop and exit) | rendered under Xvfb; interactive flows NOT TESTED |
| Real mining through the GUI | NOT RUN (policy: no pool contact without permission) | NOT RUN |
| Update fetch over HTTPS (WinHTTP / OpenSSL) | NOT TESTED against a real TLS server (plain loopback HTTP is tested) | NOT TESTED (same) |
| Scaling | Automatic, 125, 150 and 200 %, minimum window, two monitors with different sizes: captured and checked | NOT TESTED beyond 100 % |
| Tester against the real engine | two very short real benchmarks (CPU VerusHash, GPU KawPow on an AMD gfx1031) parsed correctly; a complete real test of every algorithm was NOT run | NOT RUN |
| Packaging | `package_release.ps1 -WithGui -RequireTls` run into a scratch folder: package has `FloppaMiner-GUI.exe`, `GUI.md`, the FLTK license, and the packaged GUI finds the packaged engine and its `BUILD-INFO.txt` | `Linux/build_gui.sh test` run on Ubuntu (engine + GUI + tests); the container-based `.deb` / `.tar.xz` scripts do not include the GUI yet |

Limitations to know about:

* The dashboard reads the miner's text output (there is no machine-readable
  statistics interface). The block formats were taken from the engine source and
  the engine's real `--list-*` output; a live run with real shares was not
  parsed here. If a future engine release changes a line format, a field shows
  `N/A` rather than a wrong value.
* CPU temperature and power are read from `k10temp` / `coretemp` and the RAPL
  energy counters, which only exist on Linux (RAPL may need root). Windows gives a
  normal program neither reading without a hardware driver, which FloppaMiner does
  not install, so they show N/A there. The Linux readers are tested against a
  fake `sysfs` tree, not on real hardware.
* The engine reports no stale shares, GPU load, GPU memory, CPU temperature, or
  fan / power on non-AMD hardware: those show `N/A`.
* Network latency is the time to open a TCP connection to the pool, measured by
  the GUI every 10 minutes, not a stratum round trip.
* Windows Defender can flag or remove freshly built, unsigned mining programs
  and block process launches whose command line looks like a miner. This is
  pre-existing behaviour of the engine; the GUI starts the engine the same way a
  `.bat` does and reports the Windows error text if the launch is refused.
* Continuing in the background needs the notification area on Windows; Linux
  minimizes to the taskbar.
