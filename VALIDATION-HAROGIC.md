# HAROGIC preview validation: 2026-12-31

Windows UCRT64 Release, AMD Ryzen 7 5800H; one USB receiver, serial execution.
Each mode acquired for 30 seconds at its default requested settings. Actual
rates below came from the HTRA API. No crash or API acquisition error occurred.
The table is application sample-drop telemetry, not a measured RF decoder BER.

| Mode | Actual MSps | Dropped samples | Equivalent missing time (s) | Result |
|---|---:|---:|---:|---|
| Drone Remote ID | 31.25 | 11540448 | 0.369 | Drops remain |
| ExpressLRS | 15.625 | 0 | 0.000 | No reported drops |
| FrSky | 15.625 | 0 | 0.000 | No reported drops |
| FlySky | 15.625 | 0 | 0.000 | No reported drops |
| ISDB-T | 15.625 | 0 | 0.000 | No reported drops |
| Analog TV | 15.625 | 23206272 | 1.485 | Drops remain |
| GNSS | 7.8125 | 0 | 0.000 | No reported drops |
| Motorola DTR (900 MHz FHSS) | 31.25 | 0 | 0.000 | No reported drops |
| Auracast | 31.25 | 11553024 | 0.370 | Drops remain |
| MUSE | 62.5 | 46183536 | 0.739 | Drops remain |
| GeoNetCast | 62.5 | 51468944 | 0.824 | Drops remain |
| GOES GRB | 31.25 | 0 | 0.000 | No reported drops |
| MetOp-SG DDB | 125 | 0 | 0.000 | No reported drops |
| GCOM-C1 | 125 | 0 | 0.000 | No reported drops |
| Oceansat-3 X-band dump | 125 | 0 | 0.000 | No reported drops |
| Kanopus-V | 125 | 0 | 0.000 | No reported drops |

- 11 modes had no reported drops; Remote ID, Analog TV, Auracast, MUSE and
  GeoNetCast still dropped samples. The latest run is retained without another
  algorithm change. It does not establish long-duration or multi-RX stability.
- Four X-band runs used nearly-zero quantized input. Their zero-drop results
  do not establish real-time decoding of valid wideband RF signals. MetOp-SG
  recommended capture width also exceeds the device's 125 MSps maximum.
- No known RF transmitter was supplied for every protocol. Functional coverage
  comes from synthetic decoder regressions, not an RF sensitivity certification.
- The final main regression batch had 28 successful invocations and two failed
  GNSS speed-benchmark invocations (before/after comparison of the same limit).
  GNSS tracking, navigation and position assertions passed; speed was 1.854x
  before and 2.438x after, below the unchanged >3x benchmark threshold.
- Additional FSK equivalence, numeric front-end, ragged Auracast input,
  DVB-S2/VL-SNR and single-thread fallback checks passed.
- USB/ETH source-file hashes are unchanged by the 16-mode work. Offline
  connection regressions passed, including accepting SDK results 0 and -49.
  ETH hardware throughput was not retested in this round.
- The Windows package uses a separate FFmpeg 9.1 LGPL runtime. Its packaging
  checks are recorded in RELEASE-VALIDATION-HAROGIC.md. Linux builds and a
  clean-machine Windows run have not been verified for this snapshot.

Attribution and licence terms remain those in LICENSE, ADDITIONAL-TERMS.md,
CONTRIBUTORS.md and THIRD_PARTY.md. No upstream legal notices were removed.
