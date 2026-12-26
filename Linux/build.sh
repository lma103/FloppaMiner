#!/bin/sh
set -eu

LINUX_DIR=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$LINUX_DIR/.." && pwd)
BUILD_ROOT=${FLOPPA_BUILD_ROOT:-$LINUX_DIR/build}
IMAGE=${FLOPPA_BUILD_IMAGE:-quay.io/pypa/manylinux_2_28_x86_64}
OPENSSL_TARBALL=${FLOPPA_OPENSSL_TARBALL:-}
CUDA_HOME=${FLOPPA_CUDA_HOME:-${CUDA_HOME:-}}

usage() {
    cat <<USAGE
Usage: $0 [test] [deb] [universal]

Builds FloppaMiner for Linux x86-64 (see build_arm64.sh for ARM64) from ../Windows inside a glibc 2.28 container
($IMAGE), then leaves the binaries in $BUILD_ROOT/<flavor>/.

Required:
  FLOPPA_OPENSSL_TARBALL  path to an openssl-3.x.y.tar.gz source release
Optional:
  FLOPPA_CUDA_HOME        CUDA Toolkit 12.x (default: \$CUDA_HOME); without it the CUDA backend is not built
  FLOPPA_BUILD_ROOT       build directory (default: Linux/build)
  FLOPPA_BUILD_IMAGE      container image (default: manylinux_2_28)
  FLOPPA_JOBS             parallel jobs (default: all CPUs)
USAGE
}

case "${1:-}" in -h|--help) usage; exit 0 ;; esac

if [ -z "$OPENSSL_TARBALL" ] || [ ! -f "$OPENSSL_TARBALL" ]; then
    usage >&2
    echo "error: FLOPPA_OPENSSL_TARBALL must name an existing OpenSSL source tarball" >&2
    exit 2
fi
OPENSSL_TARBALL=$(cd "$(dirname "$OPENSSL_TARBALL")" && pwd)/$(basename "$OPENSSL_TARBALL")

ENGINE=${FLOPPA_CONTAINER_ENGINE:-}
if [ -z "$ENGINE" ]; then
    if command -v podman >/dev/null 2>&1; then ENGINE=podman
    elif command -v docker >/dev/null 2>&1; then ENGINE=docker
    else echo "error: podman or docker is required" >&2; exit 2
    fi
fi

mkdir -p "$BUILD_ROOT"
OPENSSL_PREFIX="$BUILD_ROOT/openssl"
if [ ! -f "$OPENSSL_PREFIX/lib/libssl.a" ] && [ ! -f "$BUILD_ROOT/openssl-src/configdata.pm" ]; then
    rm -rf "$BUILD_ROOT/openssl-src"
    mkdir -p "$BUILD_ROOT/openssl-src"
    tar -xzf "$OPENSSL_TARBALL" -C "$BUILD_ROOT/openssl-src" --strip-components=1
    (
        cd "$BUILD_ROOT/openssl-src"
        CC=gcc ./Configure linux-x86_64 --prefix="$OPENSSL_PREFIX" --libdir=lib --openssldir=/usr/local/ssl \
            no-tests no-docs no-apps >/dev/null
    )
fi
FLAVORS="$*"
set -- run --rm
if [ "$ENGINE" = podman ]; then set -- "$@" --userns=keep-id; else set -- "$@" --user "$(id -u):$(id -g)"; fi
set -- "$@" -v "$REPO:$REPO" -v "$BUILD_ROOT:$BUILD_ROOT" -v "$(dirname "$OPENSSL_TARBALL"):$(dirname "$OPENSSL_TARBALL"):ro"
if [ -n "$CUDA_HOME" ]; then
    CUDA_HOME=$(cd "$CUDA_HOME" && pwd)
    set -- "$@" -v "$CUDA_HOME:$CUDA_HOME:ro"
fi
set -- "$@" -e FLOPPA_REPO="$REPO" -e FLOPPA_BUILD_ROOT="$BUILD_ROOT" -e FLOPPA_OPENSSL_TARBALL="$OPENSSL_TARBALL" \
    -e FLOPPA_CUDA_HOME="$CUDA_HOME" -e FLOPPA_JOBS="${FLOPPA_JOBS:-}" \
    -w "$REPO" "$IMAGE" sh "$LINUX_DIR/scripts/container_build.sh"
for flavor in $FLAVORS; do set -- "$@" "$flavor"; done
"$ENGINE" "$@"
