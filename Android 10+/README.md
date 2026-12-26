# FloppaMiner Android 10+ (CPU)

A standalone Android **CPU** mining app built from the FloppaMiner desktop
code. Everything it is made of lives in this folder. The desktop code was not
modified: its useful files were **copied** and then adapted, see
[ORIGIN_MAP.md](ORIGIN_MAP.md).

> **Honest status (2026-09-25).** Builds, and runs on a real device
> (Lenovo TB336FU, MediaTek MT8755, Android 16) against a **local simulated
> pool**: RandomX and VerusHash pass their reference vectors on the device,
> and RandomX shares are accepted by the simulator. **No share has been sent
> to a real pool** from Android: nothing is "POOL VALIDATED".
> Details in [docs/TESTS.md](docs/TESTS.md).

## Platform

| | |
|---|---|
| Minimum Android | **Android 10**, API 29 (`minSdk 29`) |
| Target | `targetSdk 36`, `compileSdk 36` |
| ABI | **arm64-v8a**. x86_64 only on request (`-PwithX86_64=true`), for an emulator; it is not shipped |
| Native | C++17, NDK r28c (28.2.13676358), CMake 3.31.6, 16 KiB pages |
| UI | Kotlin + framework Views/XML (no AndroidX, no WebView) |
| GPU | No GPU engine in this version |

## Algorithms and coins

Only those the desktop implements and documents (`Windows/docs/COIN_SUPPORT.md`,
`Windows/examples/windows/`), with its verified pools:

| Algorithm | Coin | Pools offered (taken from the desktop) |
|---|---|---|
| RandomX (rx/0) | Monero (XMR) | SupportXMR `:3333`, MoneroOcean `:10004`, C3Pool `:13333` (TCP) |
| RandomX (rx/0) | Zephyr (ZEPH) | 2Miners `:12222` (verified TLS), three regions |
| VerusHash 2.2 | VerusCoin (VRSC) | LuckPool `:3956` (TCP), three regions |
| SHA-256d | Bitcoin (BTC) | zpool `sha256.mine.zpool.ca:3333` (TCP, the port the desktop tested) |

A custom pool URL is possible (`stratum+tcp://host:port` or
`stratum+ssl://host:port`). It is marked "not verified by the project".
No coin is added just because it uses the same algorithm.

Bitcoin (added 2026-10-26): a phone earns pool shares next to ASICs, never a
block. The address is checked completely (Base58Check for `1…`/`3…`, Bech32 and
Bech32m for `bc1…`), so a typo is refused instead of mining to nowhere. The scan
uses the ARMv8 SHA2 instructions when the CPU reports them and checks itself
against the portable code at the start of every session; otherwise it runs
portable. **Not run on an ARM CPU with SHA2 yet** (see `docs/TESTS.md`).

No official logo is bundled: a round colored badge with the ticker, drawn
locally (nothing is downloaded).

## Build

Prerequisites: JDK 17, Android SDK (platform `android-36`, build-tools
36.0.0), NDK `28.2.13676358`, CMake `3.31.6`. Point to the SDK in
`local.properties` (`sdk.dir=…`, this file is not versioned) or with
`ANDROID_HOME`.

```bash
./gradlew clean assembleDebug assembleRelease
```

On Windows: `gradlew.bat clean assembleDebug assembleRelease`.

The Gradle wrapper (8.14.5) checks the SHA-256 of its distribution.

Tests:
- JVM (policies, addresses, QR, tablet optimization): `./gradlew testDebugUnitTest`
- native on the host (vectors, protocols, sessions): see [tests/README.md](tests/README.md)

## APKs produced

| File | Content |
|---|---|
| `artifacts/FloppaMiner-Android10Plus-arm64-debug.apk` | Debug, signed with the SDK debug key (installable as is) |
| `artifacts/FloppaMiner-Android10Plus-arm64-release-unsigned.apk` | **Unsigned** release (sign it with your own key) |
| `artifacts/FloppaMiner-Android10Plus-arm64-release-native-symbols.zip` | Native symbols of the release (crash debugging) |

These files are produced by the build and are not versioned (`.gitignore`).

## Install (sideload)

```bash
adb install -r artifacts/FloppaMiner-Android10Plus-arm64-debug.apk
```

Without adb: copy the APK to the device, open it, then allow installs from
that source when Android asks.

The release must be signed before installing, with **your** key. It already
comes out aligned (check with `zipalign -c -P 16 4 <apk>`), so signing is
enough:

```bash
apksigner sign --ks your-key.jks --out FloppaMiner-release.apk artifacts/FloppaMiner-Android10Plus-arm64-release-unsigned.apk
```

No signing key is, or must ever be, in this repository (`*.jks`,
`*.keystore` and `keystore.properties` are ignored).

## Usage

1. Algorithm, then coin (badge + name + ticker).
2. **Public** receiving address, typed, pasted or **scanned from a QR code**.
   The app never asks for a seed, a private key or a wallet password. It
   refuses anything that looks like a key (64 hex) or a recovery phrase.
3. Pool, optional worker.
4. Threads: Auto (depends on the mode) or manual.
5. Mode: **Eco** (¼ of the cores), **Balanced** (½), **Max** (all but one),
   or **OVERCLOCKING** (red button, see below).
6. **START MINING**. The mining screen shows the terminal (connection, jobs,
   shares, hashrate, warnings, errors), then four cards: hashrate,
   temperature, battery and shares. The **STOP** button is clearly visible.

Advanced settings: RandomX dataset (Auto/Light/Full), RandomX JIT, low
battery threshold, engine self-test.

Stored on the tablet (private preferences, excluded from backups):
algorithm, coin, pool, threads, mode, ultra-light profile, and **the last
public address used for each coin** (XMR, ZEPH, VRSC). It is prefilled at
launch. An address is saved only at START, and only if it passes the format
check, which refuses keys and recovery phrases. Never a seed, a private key,
a spend key or a mnemonic. The terminal shows the address masked
(`4AAAAA...AAAA`).

### OVERCLOCKING

A red button under the mode choice, with the warning "Will run hotter and
drain the battery faster". It turns on only after "Are you sure?" → **YES**.
It is never stored: it is **OFF at every launch** and must be confirmed again.

What it does, only with what Android allows a normal app:
- every core (Max leaves one free);
- workers at normal priority instead of `nice 10`;
- RandomX dataset built with every core;
- the fastest ARM64 paths validated by the self-test (JIT, AES, PMULL/NEON).

What it does not do: no voltage, frequency, kernel, firmware or sysfs file is
changed, no root, no vendor limit is worked around. Android and the SoC keep
the last word. **The thermal protections apply without exception**
(throttling at 40 °C, stop at 45 °C). When on, it is flagged in red:
"OVERCLOCKING ACTIVE — Temperature and power draw may increase."

### Tablet optimization

A button on the configuration screen.
- **For FloppaMiner**: "OPTIMIZE FLOPPAMINER" turns on the ultra-light
  profile (mining screen refreshed every 2 s, 200-line terminal, logcat
  limited to warnings).
- **For the rest of the tablet**: FloppaMiner **analyzes, recommends and
  guides**, never acting in the user's place. It reads what Android shows a
  normal app: apps with an icon, a short list of known packages, battery
  optimization status, and usage time if usage access is granted. It sorts
  apps into ESSENTIAL SYSTEM, USEFUL FOR MINING, OPTIONAL, BLOAT or UNKNOWN,
  and opens the app's Android settings page.
- **SAFE mode**, the default: close, restrict in the background or uninstall
  non-essential apps.
- **AGGRESSIVE mode**, after confirmation: also suggests disabling known
  optional preinstalled apps from their Android settings (reversible).
- **Never suggested**: critical components (system UI, settings, installer,
  permissions, network, telephony, Bluetooth, active keyboard and launcher,
  Play Services, WebView, storage, security) and any unknown preinstalled
  package.
- **Never run from the app**: `force-stop`, `kill`, `pm disable-user`,
  `pm uninstall` or root commands.
- Each app's CPU/RAM use is **not accessible** without root. "Heavy apps"
  relies on the foreground-service time measured by Android and on battery
  optimization exemptions.

## Permissions

| Permission | Why |
|---|---|
| `INTERNET` | Pool connection |
| `ACCESS_NETWORK_STATE` | Follow network loss, return and change |
| `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_SPECIAL_USE` | Mining runs in a visible foreground service |
| `POST_NOTIFICATIONS` | The persistent notification with STOP (Android 13+). Without it, mining does not start |
| `WAKE_LOCK` | Partial wake lock, only while mining |
| `CAMERA` | **Only** when "Scan QR" is tapped, to read the address. Frames decoded in memory, never saved. Optional: without it, type the address |
| `PACKAGE_USAGE_STATS` | **Optional**, for "Tablet optimization" only. Never requested through a dialog: the user grants it in Settings › Usage access. Data read on the spot, never saved or sent |

Visibility of other apps: apps with an icon, the launcher and keyboards (to
protect them), plus a named list of known packages (`<queries>`). No
`QUERY_ALL_PACKAGES`.

Nothing else: no boot start, no storage, location, contacts, SMS,
microphone, accessibility, device admin or VPN. No service or component is
exported except the launcher activity. No statistics sent, no ads, no
trackers.

## Foreground service

- Started **only** by pressing START. No hidden mining, no automatic start.
  `START_NOT_STICKY`: if Android stops the service, it does not restart it.
- Type `specialUse`, with the justification declared in the manifest. Never
  `systemExempted`.
- Persistent, non-dismissible notification: `FloppaMiner — XMR` /
  `323.8 H/s • 7 accepted` / `Battery 42% (charging)`, with a **STOP** button.
- The service is the source of truth. The screen only reads its state, once
  a second while visible (2 s with the ultra-light profile), and not at all
  with the screen off or the app in the background.
- Screen on, the service checks every 2 s and updates the notification every
  10 s. Screen off: checks every 5 s, notification every 60 s. Android's
  thermal listener always reacts immediately.
- After a safety stop (temperature, battery), a discreet notification gives
  the reason.
- STOP, in order: no new work, sockets closed, threads joined and RandomX
  memory released, wake lock released, notification removed, service stopped.

## Thermal safety

Applied in **every** mode, Max and **Overclocking** included. A mode changes
the thread count, never these limits.

| Battery temperature (Android) | Action |
|---|---|
| < 40 °C | Normal |
| ≥ 40 °C and < 45 °C | **"Thermal throttling"**: a single thread. Back to normal under 40 °C, at the earliest 30 s after the last reading ≥ 40 °C, to avoid oscillation |
| ≥ 45 °C | **Immediate stop**: "Mining stopped — battery temperature reached 45 °C" |

| Android thermal status (`getCurrentThermalStatus`) | Action |
|---|---|
| NONE, LIGHT | Normal |
| MODERATE | Threads × ¾ |
| SEVERE | Threads × ¼ |
| CRITICAL, EMERGENCY, SHUTDOWN | **Immediate stop** ("Thermal limit reached") |

Both rules add up: the stricter one wins. A listener reacts to every thermal
status change, and the service reads the battery again every 2 s (5 s with
the screen off). Android's thermal protections are never disabled.

The Temperature card shows the **battery** in °C and °F, plus the thermal
status. **No CPU temperature is shown**: Android gives no reliable public
access to it, and the app does not make one up.

## Battery

- Stops when the battery is **≤ the threshold** (15% by default, adjustable
  from 5 to 50%) and the battery is not charging (plugged in to a charger too weak for the load counts as not charging).
- Whatever the charger says, it also stops at **1 to 5%** (and refuses to
  start there): a weak charger can report "charging" while the battery keeps
  draining under the mining load. A reading of 0% while charging is ignored,
  and a device that reports no battery has no battery level at all.
- **Battery saver**: detected and respected. The thread count drops to the
  Eco mode's. The app does not work around it and asks for no battery
  optimization exemption.
- **Power draw** = |current| × voltage (`BatteryManager`). Shown only when
  both values are plausible (1 mA to 10 A, 2.5 to 5 V), otherwise
  "power N/A". Not shown while charging.
- **Time left**, in order of preference:
  1. Android's prediction (`getBatteryDischargePrediction`, Android 12+);
  2. the charge counter divided by the average current (`~`);
  3. the percentage trend (`~`).
  Otherwise "Calculating…" while the history fills up, or "N/A". The source
  is shown in parentheses.

## Network

Wi-Fi, mobile data and network changes: sockets of the previous network are
closed, then the miner reconnects. If the pool is unreachable (network lost,
DNS, timeout, pool down):
- the threads **pause** within a second, since a share could not be sent;
- the connection is retried with a growing delay (5 s to 60 s);
- after **2 minutes** without a pool, the wake lock is released and the
  device may sleep. It is taken again as soon as a network comes back or the
  pool answers while the device is awake. A device that went to sleep does not
  retry by itself: mining resumes the next time the device wakes up.

An explicit refusal from the pool (address refused) stops the session with a
message instead of retrying forever.

TLS: the platform's (system certificate store, SNI, host name check). No
"trust-all", no way to turn validation off.

Shares counted as "accepted" are those **the pool accepted**. A sent share is
not an accepted share; both counters are shown separately.

## ARM64 adaptations

- Upstream RandomX v1.2.3: ARM64 JIT in W^X (`RANDOMX_FLAG_SECURE`),
  hardware AES when `HWCAP_AES`, fallback to the interpreter then to
  software AES. Each path is first tested in a separate process (`:probe`):
  a path the device cannot execute ends that process, never the app.
- Full dataset (2080 MiB) only if it fits in the available memory minus a
  reserve for Android. Otherwise the official light mode. Never an OOM
  attempt.
- VerusHash 2.2: ARMv8 path (AESE/AESMC, PMULL, NEON) enabled only if the
  device has AES and PMULL **and** its results match the portable code. Every
  share is recomputed with the portable code before it is sent.
- No x86 intrinsic is compiled for ARM, and the portable code is always
  available.

## Measurements on a device

Lenovo TB336FU (MT8755: 2 × 2.6 GHz + 6 × 2.0 GHz, 8 GB, Android 16),
charging, against the local pool simulator:

| | Result |
|---|---|
| Self-test (5 paths) | 5/5 PASS: RandomX JIT, interpreter with hardware and software AES, VerusHash ARMv8 and portable |
| RandomX, full dataset, JIT, 4 threads (Balanced) | Dataset ready in 23.7 s; **~321 H/s**; shares accepted by the simulator, 0 rejected |
| Screen off | Mining continues under the wake lock, but the hashrate drops to about 170–190 H/s. This is the vendor's power policy, which the app does not work around |

## Limitations

- CPU mining on mobile is **slow** compared to a PC, and the energy/reward
  ratio is poor.
- RandomX is **memory hungry**: 2080 MiB with the full dataset, 256 MiB in
  light mode (slower).
- Battery life drops sharply. Keeping the device plugged in is recommended.
- The system's **thermal throttling** can lower the hashrate at any time, on
  top of the app's protections.
- Battery measurements (current, voltage, prediction) **depend on the
  vendor**. Some values are missing or wrong, hence the "N/A".
- The exact **CPU temperature** is not universally accessible: only the
  battery is shown.
- Some vendors **limit foreground services** or the CPU with the screen off
  (seen on the test tablet). The app does not work around these limits.
- No share has been accepted by a **real pool** from the Android app yet.
- The RandomX JIT was only verified on the tested devices. Elsewhere, the
  separate-process self-test falls back to the interpreter when needed.
- No GPU engine.

Detailed documentation: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md),
[docs/SECURITY.md](docs/SECURITY.md), [docs/TESTS.md](docs/TESTS.md).
