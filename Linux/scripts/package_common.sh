check_release_build() {
    if [ ! -x "$1/floppaminer" ] || [ ! -f "$1/BUILD-INFO.txt" ]; then
        echo "error: no floppaminer build in $1 (run Linux/build.sh or Linux/build_arm64.sh first)" >&2
        exit 2
    fi
    if ! grep -Eq '^  Test-only seams \(FLOPPA_TESTING\) \.+ no$' "$1/BUILD-INFO.txt"; then
        echo "error: $1 is a development build with test-only seams; package a release flavor" >&2
        exit 2
    fi
}

build_version() {
    sed -n 's/^FloppaMiner \([0-9][0-9.]*\) .*/\1/p' "$1/BUILD-INFO.txt" | head -n 1
}

build_has() {
    grep -Eq "^  $2 .*\.\.\. yes" "$1/BUILD-INFO.txt"
}

elf_machine() {
    readelf -h "$1" | sed -n 's/^ *Machine: *//p'
}

deb_architecture() {
    case "$(elf_machine "$1")" in
        "Advanced Micro Devices X86-64") echo amd64 ;;
        AArch64) echo arm64 ;;
        "Intel 80386") echo i386 ;;
        *) echo "error: unsupported ELF machine '$(elf_machine "$1")' in $1" >&2; exit 2 ;;
    esac
}

archive_architecture() {
    case "$(deb_architecture "$1")" in
        amd64) echo x86_64 ;;
        arm64) echo aarch64 ;;
        i386) echo i686 ;;
    esac
}

gnu_triplet() {
    case "$(deb_architecture "$1")" in
        amd64) echo x86_64-linux-gnu ;;
        arm64) echo aarch64-linux-gnu ;;
        i386) echo i686-linux-gnu ;;
    esac
}

host_matches() {
    case "$(deb_architecture "$1"):$(uname -m)" in
        amd64:x86_64|arm64:aarch64|arm64:arm64|i386:i686|i386:i386|i386:x86_64) return 0 ;;
    esac
    return 1
}

strip_binary() {
    if host_matches "$1"; then
        strip --strip-unneeded "$1"
    else
        "$(gnu_triplet "$1")-strip" --strip-unneeded "$1"
    fi
}

dynamic_needed() {
    readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

glibc_max() {
    readelf --dyn-syms -W "$1" | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1
}

glibcxx_max() {
    readelf --dyn-syms -W "$1" | grep -o 'GLIBCXX_[0-9][0-9.]*' | sed 's/GLIBCXX_//' | sort -uV | tail -n 1
}

openssl_max() {
    readelf --dyn-syms -W "$1" | grep -o 'OPENSSL_[0-9][0-9.]*' | sed 's/OPENSSL_//' | sort -uV | tail -n 1
}

libstdcxx_gcc_version() {
    case "$1" in
        3.4.2[0-5]) echo 8 ;;
        3.4.2[6-7]) echo 9 ;;
        3.4.28) echo 10 ;;
        3.4.29) echo 11 ;;
        3.4.30) echo 12 ;;
        3.4.3[1-2]) echo 13 ;;
        3.4.33) echo 14 ;;
        *) echo "error: unmapped GLIBCXX_$1" >&2; exit 2 ;;
    esac
}

is_loader_library() {
    case "$1" in
        libc.so.6|libm.so.6|libdl.so.2|libpthread.so.0|librt.so.1|ld-linux-x86-64.so.2|ld-linux-aarch64.so.1|ld-linux.so.2) return 0 ;;
    esac
    return 1
}

max_version_of() {
    function_name=$1
    shift
    for file in "$@"; do "$function_name" "$file"; done | sort -uV | tail -n 1
}

debian_depends() {
    needed=$(for file in "$@"; do dynamic_needed "$file"; done | sort -u)
    depends="libc6 (>= $(max_version_of glibc_max "$@"))"
    for lib in $needed; do
        if is_loader_library "$lib"; then continue; fi
        case "$lib" in
            libgcc_s.so.1) depends="$depends, libgcc-s1 (>= 3.0) | libgcc1 (>= 1:3.0)" ;;
            libstdc++.so.6) depends="$depends, libstdc++6 (>= $(libstdcxx_gcc_version "$(max_version_of glibcxx_max "$@")"))" ;;
            libssl.so.3|libcrypto.so.3)
                case "$depends" in *libssl3*) ;; *) depends="$depends, libssl3 (>= $(max_version_of openssl_max "$@")) | libssl3t64 (>= $(max_version_of openssl_max "$@"))" ;; esac ;;
            libX11.so.6) depends="$depends, libx11-6" ;;
            libXft.so.2) depends="$depends, libxft2" ;;
            libXext.so.6) depends="$depends, libxext6" ;;
            libXinerama.so.1) depends="$depends, libxinerama1" ;;
            libXcursor.so.1) depends="$depends, libxcursor1" ;;
            libXfixes.so.3) depends="$depends, libxfixes3" ;;
            libXrender.so.1) depends="$depends, libxrender1" ;;
            libfontconfig.so.1) depends="$depends, libfontconfig1" ;;
            libfreetype.so.6) depends="$depends, libfreetype6" ;;
            *) echo "error: no Debian dependency known for $lib" >&2; exit 2 ;;
        esac
    done
    echo "$depends"
}

copy_licenses() {
    dest=$1
    build=$2
    with_openssl=$3
    cuda_eula=$4
    install -d "$dest"
    install -m 0644 "$REPO/Windows/third_party/RandomX/LICENSE" "$dest/RandomX-BSD-3-Clause.txt"
    install -m 0644 "$REPO/Windows/third_party/nlohmann/LICENSE.MIT" "$dest/nlohmann-json-MIT.txt"
    install -m 0644 "$REPO/Windows/third_party/OpenCL-Headers/LICENSE" "$dest/OpenCL-Headers-Apache-2.0.txt"
    if build_has "$build" "CUDA backend"; then
        if [ -z "$cuda_eula" ] || [ ! -f "$cuda_eula" ]; then
            echo "error: CUDA build: set FLOPPA_CUDA_EULA to the CUDA Toolkit EULA.txt" >&2
            exit 2
        fi
        install -m 0644 "$cuda_eula" "$dest/NVIDIA-CUDA-Toolkit-EULA.txt"
    fi
    if [ "$with_openssl" = yes ]; then
        license=$(sed -n 's/^OPENSSL_INCLUDE_DIR:PATH=\(.*\)\/include$/\1/p' "$build/CMakeCache.txt")/LICENSE.txt
        if [ ! -f "$license" ]; then
            echo "error: static OpenSSL build but $license is missing" >&2
            exit 2
        fi
        install -m 0644 "$license" "$dest/OpenSSL-Apache-2.0.txt"
    fi
}
