#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the isolated FFmpeg runtime for the Windows HAROGIC package.
# Usage (MSYS2 UCRT64): bash tools/package/build_ffmpeg_windows_harogic.sh [prefix] [jobs]
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${ONAIR_FFMPEG_WORK:-$ROOT/build/ffmpeg-lgpl-windows}
PREFIX=${1:-$WORK/prefix}
JOBS=${2:-4}
VERSION=9.1
KEY=FCF986EA15E6E293A5644F10B4322F04D67658D8
[[ ${MSYSTEM:-} == UCRT64 ]] || { echo 'Use the MSYS2 UCRT64 shell.' >&2; exit 2; }
for tool in gcc g++ make nasm curl tar xz gpg pkg-config; do
    command -v "$tool" >/dev/null || { echo "Missing $tool. Install make and mingw-w64-ucrt-x86_64-nasm in addition to the documented build tools." >&2; exit 2; }
done
[[ "$WORK$PREFIX" != *' '* ]] || { echo 'FFmpeg build and prefix paths must not contain spaces.' >&2; exit 2; }
mkdir -p "$WORK/sources" "$WORK/gnupg" "$WORK/objects" "$PREFIX"
chmod 700 "$WORK/gnupg"
WORK=$(cd "$WORK" && pwd)
PREFIX=$(cd "$PREFIX" && pwd)
cd "$WORK/sources"
fetch() { [[ -s "$2" ]] || curl --fail --location --retry 3 --connect-timeout 30 --output "$2.part" "$1" && { [[ -e "$2" ]] || mv "$2.part" "$2"; }; }
fetch "https://ffmpeg.org/releases/ffmpeg-$VERSION.tar.xz" "ffmpeg-$VERSION.tar.xz"
fetch "https://ffmpeg.org/releases/ffmpeg-$VERSION.tar.xz.asc" "ffmpeg-$VERSION.tar.xz.asc"
fetch https://ffmpeg.org/ffmpeg-devel.asc ffmpeg-devel.asc
fingerprint=$(gpg --batch --homedir "$WORK/gnupg" --with-colons --import-options show-only --import ffmpeg-devel.asc 2>/dev/null | awk -F: '$1=="fpr" {print $10; exit}')
[[ "$fingerprint" == "$KEY" ]] || { echo 'Unexpected FFmpeg signing-key fingerprint.' >&2; exit 1; }
gpg --batch --homedir "$WORK/gnupg" --import ffmpeg-devel.asc
gpg --batch --homedir "$WORK/gnupg" --status-fd 1 --verify "ffmpeg-$VERSION.tar.xz.asc" "ffmpeg-$VERSION.tar.xz" > "$WORK/source-signature.log" 2>&1
grep -q 'VALIDSIG' "$WORK/source-signature.log"
sha256sum "ffmpeg-$VERSION.tar.xz" > "$WORK/source-SHA256SUMS.txt"
[[ -f "$WORK/ffmpeg-$VERSION/configure" ]] || tar -xf "ffmpeg-$VERSION.tar.xz" -C "$WORK"
cd "$WORK/objects"
if [[ ! -f config.h ]]; then
    "$WORK/ffmpeg-$VERSION/configure" \
        --prefix="$PREFIX" --target-os=mingw32 --arch=x86_64 --cc=gcc --cxx=g++ \
        --enable-shared --disable-static --disable-programs --disable-doc --disable-debug \
        --disable-autodetect --disable-gpl --disable-version3 --disable-nonfree \
        --disable-avfilter --disable-indevs --enable-indev=dshow --disable-outdevs \
        --enable-network --enable-schannel --enable-w32threads
fi
for flag in GPL VERSION3 NONFREE; do
    grep -qE "^#define CONFIG_${flag} 0$" config.h || { echo "Unexpected CONFIG_$flag" >&2; exit 1; }
done
grep -qE '^#define CONFIG_DSHOW_INDEV 1$' config_components.h
grep -qE '^#define CONFIG_RTMP_PROTOCOL 1$' config_components.h
make -j"$JOBS"
make install
# Native CMake/pkgconf use Windows paths, while FFmpeg was configured by bash.
native_prefix=$(cygpath -m "$PREFIX")
for pc in "$PREFIX"/lib/pkgconfig/*.pc; do
    sed -i "s|^prefix=.*|prefix=$native_prefix|;s|^exec_prefix=.*|exec_prefix=\${prefix}|;s|^libdir=.*|libdir=\${prefix}/lib|;s|^includedir=.*|includedir=\${prefix}/include|" "$pc"
done
mkdir -p "$PREFIX/licenses/ffmpeg"
cp "$WORK/ffmpeg-$VERSION/COPYING.LGPLv2.1" "$PREFIX/licenses/ffmpeg/COPYING.LGPLv2.1"
cp "$WORK/ffmpeg-$VERSION/LICENSE.md" "$PREFIX/licenses/ffmpeg/LICENSE.md"
cp config.h config_components.h ffbuild/config.mak "$PREFIX/licenses/ffmpeg/"
cp "$WORK/source-signature.log" "$WORK/source-SHA256SUMS.txt" "$PREFIX/licenses/ffmpeg/"
grep '^#define FFMPEG_CONFIGURATION ' config.h > "$PREFIX/licenses/ffmpeg/configuration.txt"
printf '%s\n' "$VERSION LGPL shared / unmodified official source" > "$PREFIX/.harogic-ffmpeg-build"
echo "FFmpeg ready: $PREFIX"
