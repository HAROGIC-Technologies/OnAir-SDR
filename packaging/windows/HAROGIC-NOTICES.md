# Windows HAROGIC package: binary notices

This preview is based on OnAir SDR 5.7. The application source is available at
https://github.com/HAROGIC-Technologies/OnAir-SDR under GPL-3.0-or-later and the
additional attribution terms supplied with the program. The upstream copyright,
contributors and third-party notices are retained. See LICENSE,
ADDITIONAL-TERMS.md, CONTRIBUTORS.md, THIRD_PARTY.md and LICENSES/.

Based on OnAir by Kristijonas Adomaitis - https://on-air.dev

OnAir contributors: https://github.com/adswill/OnAir-SDR/blob/main/CONTRIBUTORS.md

## FFmpeg 9.1

The package uses dynamically linked, separately replaceable FFmpeg DLLs under
LGPL-2.1-or-later: libavcodec, libavformat, libavutil, libavdevice, libswscale and
libswresample. They are built from the unmodified official FFmpeg 9.1 source.

- The exact source archive and official signature are included under
  `source/ffmpeg/`. Download origin: https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
- The rebuild script is `source/ffmpeg/build_ffmpeg_windows_harogic.sh`.
  In the application source tree it is under `tools/package/`.
- The configure command, generated configuration, source SHA-256 and signature
  verification record are under `licenses/ffmpeg/`. The release signing key
  fingerprint was checked against the FFmpeg download page.
- `CONFIG_GPL`, `CONFIG_VERSION3` and `CONFIG_NONFREE` are all zero. External
  library autodetection is disabled; x264, x265 and other external GPL encoders
  are not bundled. Native MPEG-2, H.264/HEVC, AAC, MP2/MP3, AC-3/E-AC-3 decoding
  remains available. DirectShow capture input and RTMP/network protocols remain
  enabled. The application is not linked to libavfilter.
- Replace FFmpeg only with a compatible set of DLLs of the same API major
  versions, or rebuild the application with `DECT2_FFMPEG_PREFIX` set to the
  new installation. Do not mix DLLs from different FFmpeg configurations.

To rebuild in MSYS2 UCRT64, install the tools listed in BUILD-HAROGIC.md and run:

```sh
ONAIR_FFMPEG_WORK="$PWD/ffmpeg-rebuild" bash source/ffmpeg/build_ffmpeg_windows_harogic.sh "$PWD/ffmpeg-rebuild/prefix" 4
```

The script can obtain the signed archive from the official server; the identical
archive is also supplied in this package. Licence text: `licenses/ffmpeg/` and
`LICENSES/LGPL-2.1.txt`. FFmpeg project: https://ffmpeg.org/

## Other runtime libraries

- GLFW: BSD-3-Clause; bundled licence in `licenses/glfw/`.
- GCC/libstdc++ runtime: GPL with the GCC Runtime Library Exception; notices in
  `licenses/gcc/` and `licenses/libgcc/` where supplied by the toolchain.
- MinGW-w64 libwinpthread: upstream permissive notices under
  `licenses/libwinpthread/`.
- Codec2: LGPL-2.1; source is in the application's `third_party/codec2` tree;
  bundled notices are in `licenses/codec2/`.
- HAROGIC HTRA API 0.55.100: the SDK's `htra_api.dll`, `libliquid.dll` and
  `vcomp140.dll` are copied without alteration from `htraapi/lib/windows-x64`.
  Device drivers and per-instrument calibration files are supplied separately.
- The SDK's liquid-dsp 1.3.2 runtime retains the upstream MIT licence under
  `licenses/liquid-dsp/COPYING`. `vcomp140.dll` is the Microsoft Visual C++
  OpenMP runtime supplied with the SDK and is retained without alteration.

Windows system DLLs and GPU drivers are provided by the operating system and
are not copied from the build machine. See the full THIRD_PARTY.md for code,
data, fonts and libraries compiled into the application.
