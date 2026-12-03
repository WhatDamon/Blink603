#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: bash $0 <build-directory>" >&2
    exit 2
fi

script_dir=$(cd "$(dirname "$0")" && pwd -P)
mkdir -p "$1/prefix"
build_dir=$(cd "$1" && pwd -P)
prefix="$build_dir/prefix"
work=$(mktemp -d "$build_dir/work.XXXXXXXX")
trap 'cmake -E remove_directory "$work"' EXIT

export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-12.0}"
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH

fetch() {
    local url=$1 sha256=$2
    local archive="$work/${url##*/}"
    curl --fail --silent --show-error --location --retry 3 --max-time 120 \
        --output "$archive" "$url"
    printf '%s  %s\n' "$sha256" "$archive" | shasum -a 256 --check
    tar -xf "$archive" -C "$work"
}

fetch https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz \
    60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
fetch https://github.com/libsdl-org/sdl2-compat/releases/download/release-2.32.74/sdl2-compat-2.32.74.tar.gz \
    ec68abde77e2e459c8abc4f9587b8976b5d2a657b2bfda2fb3a079b0f8924588
fetch https://download.gnome.org/sources/glib/2.90/glib-2.90.2.tar.xz \
    edf473b4f5ee70a31d2410622ee605dc4a2c8c46dbc0ec53c9abbaf3960232fd
fetch https://gitlab.freedesktop.org/slirp/libslirp/-/archive/v4.9.7/libslirp-v4.9.7.tar.gz \
    d2567fa06a6357c7755d61c67293b2c0bf069b3f2173bde6b76cf768529a1938

availability_flag=-Werror=unguarded-availability
build_cmake() {
    local source=$1
    shift
    cmake -S "$work/$source" -B "$work/$source-build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
        -DCMAKE_C_FLAGS="$availability_flag" -DCMAKE_OBJC_FLAGS="$availability_flag" "$@"
    cmake --build "$work/$source-build" --parallel 4
    cmake --install "$work/$source-build"
}

build_meson() {
    local source=$1
    shift
    CFLAGS="$availability_flag" OBJCFLAGS="$availability_flag" \
        meson setup "$work/$source-build" "$work/$source" \
        --prefix="$prefix" --libdir=lib --buildtype=release "$@"
    meson compile -C "$work/$source-build" -j 4
    meson install -C "$work/$source-build" --no-rebuild
}

build_cmake SDL3-3.4.22 -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF
build_cmake sdl2-compat-2.32.74 -DSDL2COMPAT_TESTS=OFF

# The macOS 27 SDK declares pipe2 even when the deployment target predates it.
patch -d "$work/glib-2.90.2" -p1 < "$script_dir/glib-macos-pipe2.patch"
build_meson glib-2.90.2 --auto-features=disabled \
    --force-fallback-for=libpcre2-8,intl,libffi -Dtests=false
build_meson libslirp-v4.9.7

pkg-config --modversion sdl2 sdl3 slirp
