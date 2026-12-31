# Building the Windows HAROGIC release package

Use the MSYS2 **UCRT64** terminal. A normal MSYS2 FFmpeg installation can be
used for development, but it fails the existing upstream release gate because
it enables GPL/version3 components. The release uses its own signed-source,
LGPL FFmpeg build instead. No check is disabled.

1. Prepare the dependencies documented in README.md. Additionally install:

   ```sh
   pacman -S --needed make mingw-w64-ucrt-x86_64-nasm
   ```

   MSYS2 also supplies curl, tar, xz and GnuPG, which the build script checks.
   Use a short local source/build path without spaces.

2. Build FFmpeg once (repeat builds reuse the existing objects):

   ```sh
   bash tools/package/build_ffmpeg_windows_harogic.sh
   ```

   The script downloads FFmpeg 9.1 and its official signature, pins the release
   key fingerprint, verifies the signature, builds six shared libraries and
   saves the configure command and licence files. It checks that GPL, version3
   and nonfree are disabled and DirectShow/RTMP are enabled.

3. Configure and build the application against that prefix:

   ```sh
   cmake -S . -B build-win-harogic-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON -DDECT2_BUILD_TESTS=OFF -DDECT2_FFMPEG_PREFIX="$PWD/build/ffmpeg-lgpl-windows/prefix"
   cmake --build build-win-harogic-release --target dect2 dect2cli --parallel 2
   ```

   Keep the matching HAROGIC SDK in `htraapi/inc` and
   `htraapi/lib/windows-x64`. HackRF, SoapySDR, Hamlib and RFNM are not required.

4. Prepare a **new, unused** output folder:

   ```sh
   python tools/package/package_windows_harogic.py --build build-win-harogic-release --ffmpeg-prefix build/ffmpeg-lgpl-windows/prefix --ffmpeg-sources build/ffmpeg-lgpl-windows/sources --output release/OnAir-HAROGIC-Windows-x64-preview
   ```

   This copies the GUI/CLI and SDK, resolves only the needed runtime DLLs,
   strips copied non-vendor binaries, preserves the three SDK DLLs byte for
   byte, and runs the existing DLL/export and FFmpeg release gates. It adds
   notices, rebuild instructions and the exact FFmpeg source archive. It never
   deletes an earlier release or copies per-device calibration files.

   An existing application build importing the same FFmpeg DLL API majors can
   also be supplied with `--build`; the DLL gate checks the required exports.
   Runtime tests below are still required. The 2026-12-31 preview reuses the
   previously tested application machine code and FFmpeg 9.1 API majors.

5. Check the package outside the UCRT64 shell: start
   `Start-OnAir-HAROGIC.cmd`, test a built-in FM/TV signal, then test a physical
   receiver. USB needs the HAROGIC driver; provide the instrument's own CalFile
   when needed. SDK startup can generate calibration files inside the package;
   remove those per-device files before sharing. Keep only CalFile/README.txt.
   Confirm that the receiver can start, stop and reconnect. Test ETH when a
   network instrument is available. Retain the known sample-drop limitations.

6. ZIP the complete output folder and publish it as a **pre-release**, alongside
   the matching application source snapshot and checksum. Do not upload the
   `*-checks` folder (it contains local build paths), private logs or calibration
   files. Uploading is a separate manual step; these scripts never push Git or
   create a GitHub Release. Disable upstream automatic updates for the fork.

The FFmpeg archive is already inside the binary package. The application source
and upstream notices must accompany the release. This process verifies the
build/package checks; it does not certify every decoder or every Windows PC.
