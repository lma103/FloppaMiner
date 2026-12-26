#!/bin/sh
set -eu

LINUX_DIR=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$LINUX_DIR/.." && pwd)
BUILD=${FLOPPA_GUI_BUILD_DIR:-$LINUX_DIR/build/gui}
JOBS=${FLOPPA_JOBS:-$(nproc)}
TLS=${FLOPPA_GUI_TLS:-ON}

usage() {
    cat <<USAGE
Usage: $0 [test]

Builds floppaminer and floppaminer-gui natively with the libraries of this
distribution. Output: $BUILD/floppaminer-gui next to $BUILD/floppaminer.
With "test" the GUI tests are built and run as well.

Needs a C++17 compiler, CMake 3.20+, OpenSSL development files and the X11
development files for FLTK:
  Debian / Ubuntu: apt install build-essential cmake libssl-dev libx11-dev libxft-dev libxext-dev \\
                   libxinerama-dev libxcursor-dev libxfixes-dev libxrender-dev libfontconfig-dev
Environment: FLOPPA_GUI_BUILD_DIR, FLOPPA_JOBS, FLOPPA_GUI_TLS=OFF (build without TLS on purpose)
USAGE
}

case "${1:-}" in -h|--help) usage; exit 0 ;; esac

WITH_TESTS=OFF
[ "${1:-}" = test ] && WITH_TESTS=ON

cmake -S "$REPO/Windows" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DFLOPPA_BUILD_GUI=ON \
    -DFLOPPA_BUILD_TESTS="$WITH_TESTS" -DFLOPPA_ENABLE_TLS="$TLS"
cmake --build "$BUILD" --target floppaminer floppaminer_gui -j"$JOBS"

if [ "$WITH_TESTS" = ON ]; then
    cmake --build "$BUILD" --target gui_core_test gui_controller_test gui_tester_test gui_script_player gui_engine_args_test -j"$JOBS"
    ctest --test-dir "$BUILD" -R '^gui_' --output-on-failure
fi

echo "Built: $BUILD/floppaminer-gui"
