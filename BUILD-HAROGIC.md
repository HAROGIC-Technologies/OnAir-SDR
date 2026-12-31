# Building the HAROGIC preview

## Windows x64: tested configuration

Use **MSYS2 UCRT64**, not MSYS, MINGW32, PowerShell or the MSVC developer prompt.
The current binary was built with GCC 16.2, CMake 4.5.2, Ninja, Python 3.14,
Rust 1.101, GLFW 3.5.1 and FFmpeg 9.1 (libavcodec 63). These are the tested
versions, not a claim that every older version is unsupported.

1. Install MSYS2 and open its UCRT64 terminal. Update the package database and
   installed packages with `pacman -Syu`. If it asks you to close the terminal,
   reopen UCRT64 and repeat that command before installing dependencies.
2. Install the build tools and application dependencies:

   ```sh
   pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-rust mingw-w64-ucrt-x86_64-ffmpeg mingw-w64-ucrt-x86_64-glfw mingw-w64-ucrt-x86_64-libusb
   ```

3. Download this fork and enter its root directory:

   ```sh
   git clone https://github.com/HAROGIC-Technologies/OnAir-SDR.git
   cd OnAir-SDR
   ```

   An extracted source ZIP works too. Use a short local path rather than a
   network share. Do not reuse a build directory from another path or compiler.
4. Check the tools and libraries:

   ```sh
   command -v gcc g++ cmake ninja python rustc cargo pkg-config
   pkg-config --modversion libavformat libavcodec libavutil libswscale libswresample glfw3 libusb-1.0
   ```

5. Check `htraapi/inc/htra_api.h` and the matching Windows x64 SDK libraries in
   `htraapi/lib/windows-x64`. This snapshot contains API 0.55.100. Install the
   HAROGIC USB device driver separately before using USB; ETH also needs a
   reachable instrument address and the correct port (default 5000).
6. Configure and compile the GUI and command-line receiver:

   ```sh
   cmake -S . -B build-win-ucrt64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON -DDECT2_BUILD_TESTS=OFF
   cmake --build build-win-ucrt64 --target dect2 dect2cli --parallel 2
   ```

   Initial configuration may download third-party resources and dependencies;
   network access is required. HackRF, SoapySDR, Hamlib and RFNM are not required.
7. Copy the HAROGIC runtime DLLs next to the executable:

   ```sh
   cp htraapi/lib/windows-x64/{htra_api.dll,libliquid.dll,vcomp140.dll} build-win-ucrt64/
   ```

   Put your own instrument's `CalFile` directory in `build-win-ucrt64`.
   Calibration files are not supplied in this public snapshot.
8. Start from the UCRT64 terminal:

   ```sh
   cd build-win-ucrt64
   ./dect2.exe
   ```

   Choose a HAROGIC USB UID, or choose ETH, enter the instrument IP/port and
   Connect, then Start. SDK open results 0 and -49 remain accepted.

## Release packaging

Use [BUILD-WINDOWS-RELEASE-HAROGIC.md](BUILD-WINDOWS-RELEASE-HAROGIC.md).
It builds a signed-source FFmpeg 9.1 LGPL prefix and packages the needed DLLs
without copying MSYS2's GPL FFmpeg or other radio manufacturers' runtimes.
The existing DLL/export and FFmpeg release gates remain mandatory.

## Linux x86_64 / AArch64

The source remains one tree. These platforms have not been build-tested in this
OnAir HAROGIC snapshot. Use the architecture-matching Linux HTRA SDK, a native
C++20 compiler, Rust, CMake/Ninja and the FFmpeg, GLFW, libusb, ALSA/OpenGL/TLS
development packages. Their binary releases require separate validation.
