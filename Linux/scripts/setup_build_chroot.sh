#!/bin/sh
set -eu

CHROOT=${FLOPPA_CHROOT:-/opt/floppa-build-jammy}
SUITE=${FLOPPA_CHROOT_SUITE:-jammy}
MIRROR=${FLOPPA_CHROOT_MIRROR:-http://archive.ubuntu.com/ubuntu}
PORTS=${FLOPPA_CHROOT_PORTS:-http://ports.ubuntu.com/ubuntu-ports}

usage() {
    cat <<USAGE
Usage: $0

Creates an Ubuntu $SUITE (glibc 2.35) chroot in $CHROOT with the native amd64 toolchain
and the arm64 cross toolchain, so that Linux/build_arm64.sh produces a binary that runs
on Ubuntu 22.04 and newer, Debian 12 and newer, and Kali. Run it as root on a Debian or
Ubuntu host with debootstrap installed. Downloads about 1 GB.

Then build inside it:
  mount --bind <repo> $CHROOT/repo
  chroot $CHROOT /repo/Linux/build_arm64.sh deb

Environment: FLOPPA_CHROOT, FLOPPA_CHROOT_SUITE, FLOPPA_CHROOT_MIRROR, FLOPPA_CHROOT_PORTS
USAGE
}

case "${1:-}" in -h|--help) usage; exit 0 ;; esac

if [ "$(id -u)" -ne 0 ]; then
    echo "error: run as root" >&2
    exit 2
fi
command -v debootstrap >/dev/null 2>&1 || { echo "error: debootstrap is required" >&2; exit 2; }

if [ ! -x "$CHROOT/usr/bin/apt-get" ]; then
    debootstrap --variant=minbase --arch=amd64 "$SUITE" "$CHROOT" "$MIRROR"
fi

cat > "$CHROOT/etc/apt/sources.list" <<SOURCES
deb [arch=amd64] $MIRROR $SUITE main universe
deb [arch=amd64] $MIRROR $SUITE-updates main universe
deb [arch=amd64] http://security.ubuntu.com/ubuntu $SUITE-security main universe
deb [arch=arm64] $PORTS $SUITE main universe
deb [arch=arm64] $PORTS $SUITE-updates main universe
deb [arch=arm64] $PORTS $SUITE-security main universe
SOURCES

mount -t proc proc "$CHROOT/proc"
trap 'umount "$CHROOT/proc"' EXIT

run() {
    chroot "$CHROOT" /usr/bin/env -i HOME=/root PATH=/usr/sbin:/usr/bin:/sbin:/bin TERM=dumb DEBIAN_FRONTEND=noninteractive "$@"
}

run dpkg --add-architecture arm64
run apt-get update
run apt-get install -y --no-install-recommends ca-certificates build-essential cmake ninja-build make \
    crossbuild-essential-arm64 pkg-config python3 dpkg-dev fakeroot xz-utils binutils file git \
    libssl-dev libssl-dev:arm64 libx11-dev:arm64 libxft-dev:arm64 libxext-dev:arm64 libxinerama-dev:arm64 \
    libxcursor-dev:arm64 libxfixes-dev:arm64 libxrender-dev:arm64 libfontconfig-dev:arm64
echo "chroot ready: $CHROOT"
