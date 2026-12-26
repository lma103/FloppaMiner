#!/bin/sh
set -eu

LINUX_DIR=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$LINUX_DIR/.." && pwd)
SOURCE=${FLOPPA_SOURCE:-$REPO/Windows}
BUILD_ROOT=${FLOPPA_BUILD_ROOT:-$LINUX_DIR/build}
JOBS=${FLOPPA_JOBS:-$(nproc)}
OPENSSL_TARBALL=${FLOPPA_OPENSSL_TARBALL:-}
TRIPLET=aarch64-linux-gnu

usage() {
    cat <<USAGE
Usage: $0 [test] [deb] [universal] [gui]

Builds FloppaMiner for Linux ARM64 (AArch64) from ../Windows. On an ARM64 host
it builds natively; elsewhere it cross-compiles with $TRIPLET-g++.
Output: $BUILD_ROOT/arm64-<flavor>/

Flavors:
  test       tests and test-only seams on (for ctest)
  deb        release binary and desktop GUI linked to the system libssl3 and X11 libraries (input of Debian/package_deb.sh)
  universal  release binary with OpenSSL, libstdc++ and libgcc static (needs FLOPPA_OPENSSL_TARBALL)
  gui        floppaminer and floppaminer-gui (FLTK) with the system X11 libraries

Environment:
  FLOPPA_OPENSSL_TARBALL  openssl-3.x source tarball, only for the universal flavor
  FLOPPA_QEMU_SYSROOT     arm64 sysroot handed to qemu-aarch64 -L; when set, ctest runs the tests through
                          qemu-aarch64 (for example /usr/aarch64-linux-gnu, or the root of a build chroot)
  FLOPPA_BUILD_ROOT, FLOPPA_JOBS, FLOPPA_SOURCE
USAGE
}

case "${1:-}" in -h|--help) usage; exit 0 ;; esac

case "$(uname -m)" in
    aarch64|arm64)
        TOOLCHAIN=
        ;;
    *)
        if ! command -v "$TRIPLET-g++" >/dev/null 2>&1; then
            usage >&2
            echo "error: $TRIPLET-g++ not found; install crossbuild-essential-arm64 (Debian/Ubuntu) and the arm64 libssl-dev" >&2
            exit 2
        fi
        TOOLCHAIN="-DCMAKE_TOOLCHAIN_FILE=$LINUX_DIR/toolchains/aarch64-linux-gnu.cmake"
        ;;
esac

[ "$#" -gt 0 ] || set -- test deb

build_static_openssl() {
    prefix="$BUILD_ROOT/arm64-openssl"
    if [ -f "$prefix/lib/libssl.a" ]; then
        echo "$prefix"
        return
    fi
    if [ -z "$OPENSSL_TARBALL" ] || [ ! -f "$OPENSSL_TARBALL" ]; then
        echo "error: the universal flavor needs FLOPPA_OPENSSL_TARBALL" >&2
        exit 2
    fi
    src="$BUILD_ROOT/arm64-openssl-src"
    rm -rf "$src"
    mkdir -p "$src"
    tar -xzf "$OPENSSL_TARBALL" -C "$src" --strip-components=1
    (
        cd "$src"
        if [ -n "$TOOLCHAIN" ]; then
            ./Configure linux-aarch64 --cross-compile-prefix="$TRIPLET-" --prefix="$prefix" --libdir=lib \
                --openssldir=/usr/local/ssl no-tests no-docs no-apps >/dev/null
        else
            ./Configure linux-aarch64 --prefix="$prefix" --libdir=lib --openssldir=/usr/local/ssl no-tests no-docs no-apps >/dev/null
        fi
        make -j"$JOBS" >/dev/null
        make install_sw >/dev/null
    )
    cp "$src/LICENSE.txt" "$prefix/LICENSE.txt"
    echo "$prefix"
}

configure_and_build() {
    flavor=$1
    shift
    dir="$BUILD_ROOT/arm64-$flavor"
    cmake -S "$SOURCE" -B "$dir" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release $TOOLCHAIN "$@"
    cmake --build "$dir" -j"$JOBS"
}

for flavor in "$@"; do
    case "$flavor" in
        test)
            configure_and_build test -DFLOPPA_BUILD_TESTS=ON
            ;;
        deb)
            configure_and_build deb -DFLOPPA_BUILD_TESTS=OFF -DFLOPPA_BUILD_GUI=ON -DCMAKE_SKIP_RPATH=ON
            ;;
        universal)
            prefix=$(build_static_openssl)
            configure_and_build universal -DFLOPPA_BUILD_TESTS=OFF -DOPENSSL_ROOT_DIR="$prefix" -DOPENSSL_USE_STATIC_LIBS=TRUE \
                "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"
            ;;
        gui)
            configure_and_build gui -DFLOPPA_BUILD_TESTS=OFF -DFLOPPA_BUILD_GUI=ON
            ;;
        *)
            echo "unknown flavor: $flavor (expected test, deb, universal or gui)" >&2
            exit 2
            ;;
    esac
    echo "built: $BUILD_ROOT/arm64-$flavor"
done
