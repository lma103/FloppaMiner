#!/bin/sh
set -eu

LINUX_DIR=$(cd "$(dirname "$0")/.." && pwd)
REPO=$(cd "$LINUX_DIR/.." && pwd)
BUILD=${1:-$LINUX_DIR/build/universal}
OUT=${FLOPPA_UNIVERSAL_OUT:-$LINUX_DIR/Universal/out}
CUDA_EULA=${FLOPPA_CUDA_EULA:-}

. "$LINUX_DIR/scripts/package_common.sh"

check_release_build "$BUILD"
VERSION=$(build_version "$BUILD")
NAME="floppaminer-${VERSION}-linux-$(archive_architecture "$BUILD/floppaminer")"

for lib in $(dynamic_needed "$BUILD/floppaminer"); do
    if ! is_loader_library "$lib"; then
        echo "error: the universal binary must only need glibc, but it needs $lib" >&2
        exit 2
    fi
done

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
ROOT="$STAGE/$NAME"

install -D -m 0755 "$BUILD/floppaminer" "$ROOT/floppaminer"
strip_binary "$ROOT/floppaminer"
install -m 0755 "$LINUX_DIR/Universal/run.sh" "$ROOT/run.sh"
install -m 0644 "$LINUX_DIR/README.md" "$ROOT/README.md"
install -m 0644 "$LINUX_DIR/THIRD_PARTY_NOTICES.md" "$ROOT/THIRD_PARTY_NOTICES.md"
install -m 0644 "$REPO/Windows/CHANGELOG.md" "$ROOT/CHANGELOG.md"
install -m 0644 "$REPO/Windows/docs/CONFIGURATION.md" "$ROOT/CONFIGURATION.md"
install -m 0644 "$BUILD/BUILD-INFO.txt" "$ROOT/BUILD-INFO.txt"
copy_licenses "$ROOT/LICENSES" "$BUILD" yes "$CUDA_EULA"
for folder in single dual; do
    install -d "$ROOT/examples/$folder"
    install -m 0755 "$LINUX_DIR/examples/$folder/"*.sh "$ROOT/examples/$folder/"
done

if build_has "$BUILD" "CUDA backend"; then
    RUNTIME_LIBS="libOpenCL.so.1 (OpenCL), libcuda.so.1 (CUDA)"
    CUDA_STATIC=", CUDA runtime, NVRTC"
else
    RUNTIME_LIBS="libOpenCL.so.1 (OpenCL)"
    CUDA_STATIC=""
fi
{
    echo
    echo "Universal Linux package"
    echo "-----------------------"
    echo "  Minimum glibc ...................... $(glibc_max "$ROOT/floppaminer")"
    echo "  Shared libraries needed at start ... $(dynamic_needed "$ROOT/floppaminer" | tr '\n' ' ')"
    echo "  Loaded at run time if present ...... $RUNTIME_LIBS"
    echo "  Linked statically .................. libstdc++, libgcc, OpenSSL $(sed -n 's/^#[[:space:]]*define OPENSSL_VERSION_STR "\(.*\)"/\1/p' "$(sed -n 's/^OPENSSL_INCLUDE_DIR:PATH=//p' "$BUILD/CMakeCache.txt")/openssl/opensslv.h")$CUDA_STATIC"
} >> "$ROOT/BUILD-INFO.txt"

find "$ROOT" -type d -exec chmod 0755 {} +
mkdir -p "$OUT"
ARCHIVE="$OUT/$NAME.tar.xz"
EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$REPO" log -1 --format=%ct)}
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$EPOCH" -C "$STAGE" -cf - "$NAME" | xz -9e -T0 > "$ARCHIVE"
echo "$ARCHIVE"
