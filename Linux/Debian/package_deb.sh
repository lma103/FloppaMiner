#!/bin/sh
set -eu

LINUX_DIR=$(cd "$(dirname "$0")/.." && pwd)
REPO=$(cd "$LINUX_DIR/.." && pwd)
BUILD=${1:-$LINUX_DIR/build/deb}
OUT=${FLOPPA_DEB_OUT:-$LINUX_DIR/Debian/out}
CUDA_EULA=${FLOPPA_CUDA_EULA:-}
MAINTAINER=${FLOPPA_DEB_MAINTAINER:-"$(git -C "$REPO" config user.name) <$(git -C "$REPO" config user.email)>"}

. "$LINUX_DIR/scripts/package_common.sh"

check_release_build "$BUILD"
UPSTREAM=$(build_version "$BUILD")
REVISION=${FLOPPA_DEB_REVISION:-1}
VERSION="$UPSTREAM-$REVISION"
EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$REPO" log -1 --format=%ct)}

DEB_ARCH=$(deb_architecture "$BUILD/floppaminer")

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
ROOT="$STAGE/floppaminer_${VERSION}_${DEB_ARCH}"
DOC="$ROOT/usr/share/doc/floppaminer"

install -D -m 0755 "$BUILD/floppaminer" "$ROOT/usr/bin/floppaminer"
strip_binary "$ROOT/usr/bin/floppaminer"
WITH_GUI=no
if [ -x "$BUILD/floppaminer-gui" ]; then
    WITH_GUI=yes
    install -D -m 0755 "$BUILD/floppaminer-gui" "$ROOT/usr/bin/floppaminer-gui"
    strip_binary "$ROOT/usr/bin/floppaminer-gui"
    install -D -m 0644 "$LINUX_DIR/Debian/floppaminer.desktop" "$ROOT/usr/share/applications/floppaminer.desktop"
    install -D -m 0644 "$LINUX_DIR/Debian/floppaminer.png" "$ROOT/usr/share/icons/hicolor/256x256/apps/floppaminer.png"
fi

install -d "$DOC"
install -m 0644 "$LINUX_DIR/README.md" "$DOC/README.md"
install -m 0644 "$LINUX_DIR/THIRD_PARTY_NOTICES.md" "$DOC/THIRD_PARTY_NOTICES.md"
install -m 0644 "$REPO/Windows/docs/CONFIGURATION.md" "$DOC/CONFIGURATION.md"
install -m 0644 "$BUILD/BUILD-INFO.txt" "$DOC/BUILD-INFO.txt"
gzip -9n -c "$REPO/Windows/CHANGELOG.md" > "$DOC/changelog.gz"
case "$DEB_ARCH" in
    amd64) BUILD_NOTE="built from the Windows sources (Windows/src) in the manylinux_2_28 container." ;;
    *) BUILD_NOTE="built for $DEB_ARCH from the Windows sources (Windows/src) against glibc $(glibc_max "$ROOT/usr/bin/floppaminer") or newer." ;;
esac
cat <<DEBCHANGELOG | gzip -9n > "$DOC/changelog.Debian.gz"
floppaminer ($VERSION) unstable; urgency=medium

  * Linux $DEB_ARCH package of FloppaMiner $UPSTREAM, $BUILD_NOTE

 -- $MAINTAINER  $(LC_ALL=C date -u -R -d "@$EPOCH")
DEBCHANGELOG
chmod 0644 "$DOC/changelog.gz" "$DOC/changelog.Debian.gz"
copy_licenses "$DOC/LICENSES" "$BUILD" no "$CUDA_EULA"
if [ -x "$BUILD/floppaminer-gui" ]; then
    install -m 0644 "$REPO/Windows/docs/GUI.md" "$DOC/GUI.md"
    install -m 0644 "$REPO/Windows/third_party/FLTK/COPYING" "$DOC/LICENSES/FLTK-LGPL-2.0-with-exception.txt"
fi
for folder in single dual; do
    install -d "$DOC/examples/$folder"
    install -m 0644 "$LINUX_DIR/examples/$folder/"*.sh "$DOC/examples/$folder/"
done

cat > "$DOC/copyright" <<COPYRIGHT
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: FloppaMiner
Comment: The FloppaMiner source tree has no license file of its own; its owner
 decides its license. Third-party components and their terms are listed in
 /usr/share/doc/floppaminer/THIRD_PARTY_NOTICES.md and their full texts are in
 /usr/share/doc/floppaminer/LICENSES/.

Files: *
Copyright: FloppaMiner authors
License: other
 All rights reserved by the FloppaMiner owner.

Files: usr/bin/floppaminer usr/bin/floppaminer-gui
Copyright: 2018-2019 tevador; 2014-2019 The Monero Project (RandomX)
 2013-2023 Niels Lohmann (JSON for Modern C++)
 FLTK project (GUI, LGPL-2 with exception)
 NVIDIA Corporation (CUDA runtime, NVRTC, PTX compiler)
License: BSD-3-Clause and MIT and NVIDIA-CUDA-EULA
 See /usr/share/doc/floppaminer/LICENSES/.
COPYRIGHT
chmod 0644 "$DOC/copyright"

if [ "$WITH_GUI" = yes ]; then
    DEPENDS=$(debian_depends "$ROOT/usr/bin/floppaminer" "$ROOT/usr/bin/floppaminer-gui")
else
    DEPENDS=$(debian_depends "$ROOT/usr/bin/floppaminer")
fi
INSTALLED_SIZE=$(du -sk "$ROOT/usr" | cut -f1)

if [ "$WITH_GUI" = yes ]; then
    GUI_DESC=" The desktop interface is in the application menu as FloppaMiner (command
 floppaminer-gui): search for it like any other application."
else
    GUI_DESC=""
fi

case "$DEB_ARCH" in
    arm64)
        SUMMARY="CPU and GPU cryptocurrency miner for ARM64"
        ARCH_DESC=" On ARM64 the CPU algorithms use the ARMv8 AES, PMULL and SHA-2 instructions
 when the CPU reports them and a portable path otherwise (decided at run
 time), and RandomX runs its AArch64 JIT. Defaults suit small, passively
 cooled devices; see the README for the Nintendo Switch."
        SUGGESTS="mesa-opencl-icd"
        ;;
    *)
        SUMMARY="GPU and CPU cryptocurrency miner for AMD and NVIDIA"
        ARCH_DESC=""
        SUGGESTS="mesa-opencl-icd, nvidia-opencl-icd"
        ;;
esac

EXTRA_DESC="$ARCH_DESC"
if [ -n "$GUI_DESC" ]; then
    if [ -n "$EXTRA_DESC" ]; then
        EXTRA_DESC="$EXTRA_DESC
$GUI_DESC"
    else
        EXTRA_DESC="$GUI_DESC"
    fi
fi

if build_has "$BUILD" "CUDA backend"; then
    BACKEND_DESC=" One binary contains both GPU backends: OpenCL for AMD (ROCm, AMDGPU-PRO or
 Mesa rusticl) and CUDA for NVIDIA. libOpenCL.so.1 and the NVIDIA driver
 libcuda.so.1 are loaded at run time when present, so the miner also starts
 on a machine without them and mines on whatever is available, down to the
 CPU alone."
else
    BACKEND_DESC=" This build has the OpenCL backend only (AMD, Intel and NVIDIA through their
 OpenCL drivers) and no CUDA. libOpenCL.so.1 is loaded at run time when
 present, so the miner also starts on a machine without it and mines on the
 CPU alone."
fi

install -d "$ROOT/DEBIAN"
cat > "$ROOT/DEBIAN/control" <<CONTROL
Package: floppaminer
Version: $VERSION
Architecture: $DEB_ARCH
Maintainer: $MAINTAINER
Installed-Size: $INSTALLED_SIZE
Depends: $DEPENDS
Recommends: ocl-icd-libopencl1
Suggests: $SUGGESTS
Section: utils
Priority: optional
Description: $SUMMARY
 FloppaMiner mines KawPow, FiroPoW, Etchash, Autolykos v2, FishHash and
 NexaPoW on GPUs, RandomX (rx/0) and VerusHash 2.2 on CPUs, and Bitcoin
 SHA-256d on the CPU and the GPU, alone or on the GPU and the CPU at the
 same time.
 .
$BACKEND_DESC
$EXTRA_DESC
CONTROL

find "$ROOT" -type d -exec chmod 0755 {} +
mkdir -p "$OUT"
DEB="$OUT/floppaminer_${VERSION}_${DEB_ARCH}.deb"
fakeroot dpkg-deb --root-owner-group -Zxz --build "$ROOT" "$DEB" >/dev/null
echo "$DEB"
