# OnAir SDR — HAROGIC Edition

This fork uses the HAROGIC HTRA API directly. Hardware input is limited to
HAROGIC USB and Ethernet receivers. The built-in test signals, IQ file playback,
spectrum, waterfall, demodulators and audio output are retained.

Other manufacturers' native receiver drivers and the HackRF, SoapySDR, Hamlib
and RFNM build dependencies have been removed. This does not remove the
third-party media/DSP libraries used by the application.

## Windows build (MSYS2 UCRT64)

Use the MSYS2 UCRT64 terminal with GCC, CMake, Ninja, pkg-config, Python and Rust.
The media/UI dependencies are FFmpeg, GLFW and libusb. Install them with:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-rust mingw-w64-ucrt-x86_64-ffmpeg mingw-w64-ucrt-x86_64-glfw mingw-w64-ucrt-x86_64-libusb
```

Place the matching HAROGIC SDK header at `htraapi/inc/htra_api.h`. Configure and build:

```sh
cmake -S . -B build-win-ucrt64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON
cmake --build build-win-ucrt64 --target dect2 --parallel 2
```

Place the SDK's `htra_api.dll`, `libliquid.dll`, `vcomp140.dll` and the device's
`CalFile` directory in `build-win-ucrt64`. Install the HAROGIC USB device driver
before using USB. Start from the build directory so the SDK can find its files:

```sh
cd build-win-ucrt64
./dect2.exe
```

The MSYS2 terminal supplies the media/UI runtime DLL search path for development.
A redistributable package must also contain the executable's transitive runtime
dependencies; copying the executable alone is insufficient.

## Linux

Use a native C++20 toolchain, CMake, Ninja, pkg-config, Python and a current Rust
toolchain. Install the development packages for FFmpeg, GLFW, libusb, ALSA,
OpenGL and TLS required by the application. Use the HAROGIC SDK libraries for
the machine's architecture (x86_64 or AArch64), not the Windows DLLs.

```sh
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON
cmake --build build-linux --target dect2 --parallel 2
```

Make the SDK's `libhtraapi.so.0`/`libhtraapi.so` and companion libraries available
to the dynamic loader, install the SDK USB configuration and udev rules, and
provide the device's calibration files before starting the application. The
HAROGIC-only changes are currently build-verified on Windows UCRT64; Linux
requires separate native validation.

## Connecting receivers

- USB: select the detected HAROGIC UID in Source, then Start.
- Ethernet: select HAROGIC ETH, enter the actual IPv4 address and port (default
  5000), and click Connect. This reads the UID and capabilities without starting
  IQ acquisition, then selects a source named by IP and port. Click Start to acquire.
- For multiple receivers, repeat Connect for each device's address in its RX tab.
  Different UIDs can be used independently; a UID already acquiring in another RX
  remains protected against duplicate access.
- Connection records currently last for this application session. Reconnect them
  after restarting the program.
- Device_Open return values 0 and -49 are accepted. -49 is logged as a firmware/API
  mismatch; matching firmware and API versions remain recommended.

The original upstream test suite includes tests for hardware removed from this
edition. Normal builds leave DECT2_BUILD_TESTS off; those vendor-specific tests
are not supported by this reduced source tree.

## Attribution and licence

Based on OnAir by Kristijonas Adomaitis - https://on-air.dev

OnAir contributors: https://github.com/adswill/OnAir-SDR/blob/main/CONTRIBUTORS.md

GPL-3.0-or-later, with the upstream additional attribution terms. See LICENSE,
ADDITIONAL-TERMS.md, CONTRIBUTORS.md and THIRD_PARTY.md. Upstream notices and
third-party licences are retained.

## Windows release packaging

Read [BUILD-WINDOWS-RELEASE-HAROGIC.md](BUILD-WINDOWS-RELEASE-HAROGIC.md).
The release uses its own signed-source FFmpeg 9.1 LGPL DLLs and the original
upstream DLL/export and FFmpeg gates. The MSYS2 FFmpeg package remains a
development dependency, not the runtime to copy into a release.

This is a preview with the sample-drop and RF validation limits recorded in
[VALIDATION-HAROGIC.md](VALIDATION-HAROGIC.md). The application, USB/ETH source
and accepting Device_Open 0/-49 are unchanged by the packaging work.
Obtain HAROGIC updates from https://github.com/HAROGIC-Technologies/OnAir-SDR;
do not install an upstream update over this fork.

Upstream Actions definitions are retained as `.disabled` reference files under
`.github/upstream-workflows-disabled` and do not execute in this source snapshot.
