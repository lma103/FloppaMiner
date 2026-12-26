# FloppaMiner

> **This project is abandoned.** I am not working on it anymore: no updates, no fixes, no support. The code stays available under the MIT license, so feel free to fork it.

FloppaMiner is a cryptocurrency mining app for Windows, Linux and Android.

You choose a coin, enter your wallet address and a pool, and press start. The app shows your hashrate, your accepted shares and your temperatures while it runs.

## What it does

- **Windows and Linux:** mines with the graphics card, the processor, or both at the same time. It has a graphical interface and a command line.
- **Android 10 and later:** mines with the processor.
- **Failover (Windows and Linux):** switches to a backup pool if the main one stops responding.
- **Temperature protection:** slows down or stops when the hardware gets too hot.
- **No developer fee:** the app only mines to the wallet you enter.

## Supported coins

| Mined with | Coins |
|---|---|
| Graphics card | Ravencoin, Neoxa, Ethereum Classic, Firo, Ergo, Iron Fish, Bitcoin |
| Processor | Monero, Zephyr, Verus, Bitcoin |

On Android: Monero, Zephyr, Verus and Bitcoin.

AMD graphics cards are supported. NVIDIA support is included but has not been tested on real hardware (sorry).

## Download

The builds are on the [releases page](../../releases/latest).

## Source code

- `Windows/`: the miner and its graphical interface (C++, CMake). Package with `Windows/package_release.ps1`.
- `Linux/`: build and packaging scripts for Linux, using the sources in `Windows/`.
- `Android 10+/`: the Android app (Gradle).

## License

[MIT](LICENSE). Third-party code keeps its own license, see [the notices](Windows/THIRD_PARTY_NOTICES.md).
