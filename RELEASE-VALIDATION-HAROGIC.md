# Windows HAROGIC FFmpeg release validation

Date: 2026-12-31. This is a publishable **preview**, retaining the known
sample-drop and RF validation limits in VALIDATION-HAROGIC.md.

## Changes in this packaging round

- Built unmodified official FFmpeg 9.1 source after verifying its release
  signature against the pinned FFmpeg signing-key fingerprint.
- GPL, version3 and nonfree configuration switches are disabled. Shared DLLs
  are used; the selected FFmpeg API versions match the existing application
  imports. MSYS2's FFmpeg and its external GPL codec dependencies are absent.
- Added independent FFmpeg build and HAROGIC-only packaging scripts, accurate
  binary notices, the exact FFmpeg source archive/signature and rebuild recipe.
- Collected 16 EXE/DLL files rather than the earlier 123-file runtime candidate.
- Kept the previously tested application machine code. No capture, reconnect,
  demodulator, ring-buffer or sample-drop code changed in this round.

## Executed checks

| Check | Result |
|---|---|
| Original check_win_dlls.sh | PASS: all 16 EXE/DLL imports resolved; shipped function exports present |
| Original check_lgpl_bundle.sh | PASS without changing or disabling the gate |
| Native CMake/pkg-config prefix resolution | PASS: all six FFmpeg libraries resolved to the separate prefix |
| Runtime FFmpeg licence/configuration | LGPL-2.1-or-later; no enabled GPL/version3/nonfree switch |
| Decoder availability | MPEG-2, H.264, HEVC, AAC, MP2, MP3, AC-3, E-AC-3, Opus found |
| Capture/network availability | DirectShow, RTMP and HTTPS enabled |
| test_dolby_audio | PASS |
| test_synth_media | PASS: synthetic FM/ATV and DVB-T picture/audio round trips |
| test_videogen | PASS for executed cases; external-x264 sender case and Windows streaming branch skipped |
| Physical USB FM, 10 seconds | PASS outside MSYS2 PATH: normal exit, zero reported drops, no IQ error; actual -49 open accepted |
| GUI native offline self-test | PASS: fresh profile, FM stereo/RDS locked, spectrum/waterfall rendered, native screenshot and normal exit |
| Application machine-code .text sections | GUI and CLI identical to the earlier tested build |
| HAROGIC SDK DLLs | All three byte-for-byte identical to the supplied SDK |
| Protected core/app source files | All 4817 file hashes unchanged |

Media regression processes and GUI/USB smoke tests used the packaged DLLs with
MSYS2 excluded from PATH. The GUI was checked through the application's own
`--hidden/--shot` offline self-test, not manual UI/audio interaction. The generic
desktop automation helper was unavailable; no such interaction is claimed.

## Limits retained

- Five modes (Remote ID, Analog TV, Auracast, MUSE, GeoNetCast) still have the
  previously reported drops. They were intentionally not modified or retested
  as part of the FFmpeg packaging work. Do not describe the release as zero-drop.
- X-band zero-drop measurements used nearly-zero quantized input; valid RF
  wideband real-time decoding was not established.
- USB/ETH and accepting SDK returns 0/-49 are preserved. This round physically
  tested USB with -49; ETH throughput and a clean Windows installation were not
  tested. Driver installation and the instrument's own calibration remain
  prerequisites. No instrument calibration or private user profile is shipped.
- Optional speech models and external GPL encoders are not bundled. The RTMP
  protocol was enumerated, but the original RTMP sender regression requires
  x264 and was skipped. No claim of complete RF decoder verification is made.
- Publish as a GitHub pre-release together with this matching application source.
  No Git remote, commit or release was pushed by these scripts.
