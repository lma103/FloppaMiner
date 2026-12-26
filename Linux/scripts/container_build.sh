#!/bin/sh
set -eu

REPO=${FLOPPA_REPO:?}
BUILD_ROOT=${FLOPPA_BUILD_ROOT:?}
OPENSSL_TARBALL=${FLOPPA_OPENSSL_TARBALL:?}
CUDA_HOME=${FLOPPA_CUDA_HOME:-}
JOBS=${FLOPPA_JOBS:-}
[ -n "$JOBS" ] || JOBS=$(nproc)
FLAVORS=${*:-test deb universal}

OPENSSL_PREFIX="$BUILD_ROOT/openssl"

if [ ! -f "$OPENSSL_PREFIX/lib/libssl.a" ] || [ ! -f "$OPENSSL_PREFIX/lib/libssl.so.3" ]; then
    if [ ! -f "$BUILD_ROOT/openssl-src/configdata.pm" ]; then
        echo "error: OpenSSL is not configured in $BUILD_ROOT/openssl-src (run Linux/build.sh)" >&2
        exit 2
    fi
    rm -rf "$OPENSSL_PREFIX"
    (
        cd "$BUILD_ROOT/openssl-src"
        make -j"$JOBS" >/dev/null
        make install_sw >/dev/null
    )
    cp "$BUILD_ROOT/openssl-src/LICENSE.txt" "$OPENSSL_PREFIX/LICENSE.txt"
fi

configure_and_build() {
    flavor=$1
    shift
    dir="$BUILD_ROOT/$flavor"
    if [ -n "$CUDA_HOME" ] && [ -x "$CUDA_HOME/bin/nvcc" ]; then
        set -- "$@" "-DCMAKE_CUDA_COMPILER=$CUDA_HOME/bin/nvcc" "-DCUDAToolkit_ROOT=$CUDA_HOME" \
            "-DCMAKE_CUDA_HOST_COMPILER=$(command -v g++)" \
            "-DCMAKE_CUDA_FLAGS=-allow-unsupported-compiler -D_GLIBCXX_DO_NOT_USE_BUILTIN_TRAITS -U__BFLT16_DIG__ --threads=0"
    else
        set -- "$@" -DFLOPPA_ENABLE_CUDA=OFF
    fi
    cmake -S "$REPO/Windows" -B "$dir" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
        -DOPENSSL_ROOT_DIR="$OPENSSL_PREFIX" "$@"
    cmake --build "$dir" -j"$JOBS"
}

for flavor in $FLAVORS; do
    case "$flavor" in
        test)
            configure_and_build test -DFLOPPA_BUILD_TESTS=ON -DOPENSSL_USE_STATIC_LIBS=TRUE \
                "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"
            ;;
        deb)
            configure_and_build deb -DFLOPPA_BUILD_TESTS=OFF -DOPENSSL_USE_STATIC_LIBS=FALSE -DCMAKE_SKIP_RPATH=ON
            ;;
        universal)
            configure_and_build universal -DFLOPPA_BUILD_TESTS=OFF -DOPENSSL_USE_STATIC_LIBS=TRUE \
                "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"
            ;;
        *)
            echo "unknown flavor: $flavor (expected test, deb or universal)" >&2
            exit 2
            ;;
    esac
done
