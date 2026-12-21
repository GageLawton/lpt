# Changelog

All notable changes to lpt are documented here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Added
- Internet aircraft feed for `lpt-web` (`--source net`, adsb.lol by default, `--net-url`/`--net-radius`/`--net-interval`/`--net-key`), with optional OpenSSL for HTTPS (PR #206, #207).
- `--source rtlsdr|replay|net`, and SSE `stats.source`, `linkUp`, `provider`, `pollAgeMs`; DSP-only counters are null for `net` (PR #206).
- `lpt-web` browser scope served over SSE, with `partialPlanes` (aircraft heard by callsign/squawk/emergency only), receiver-health stats and palette options (PR #146, #148).
- Decoders for surface position (TC 5–8), GNSS altitude (TC 20–22), DF5/21 squawk and TC 28 emergency status (PR #146).
- CI: format, build/test, coverage and ASan/UBSan jobs (PR #146, #148).
- `CHANGELOG.md`, README quick start and platform-support table, and `docs/ARCHITECTURE.md` (PR #199, #200).
- `tools/mock-feed.mjs`: serves the web UI with simulated `/events` data, no hardware or C++ build needed (PR #168).
- `lastSeenAgeMs` per aircraft in the SSE feed, computed by the server (PR #209).
- A synthesized 2 MS/s IQ capture (`tests/data/sample.cu8`) with an end-to-end decode test; it also works as a no-dongle replay demo (PR #215).

### Changed
- Source tree reformatted with `clang-format` (PR #148).
- `lpt-web` and the tests build without librtlsdr or `pkg-config`; RTL-SDR support is auto-detected (`-DLPT_WITH_RTLSDR`). Without it `lpt-web` needs `--source net` or `--replay` (PR #205, #206).

### Removed
- The unused `POST /select/{hex}` route and the browser's call to it; selection is browser-only (PR #212).

### Fixed
- Demodulator uses 2 samples per bit at 2 MSPS and takes the frame length from the DF; frames without an ICAO address no longer create ghost aircraft (PR #201).
- Airborne altitude decoding for Q=1 and Gillham codes (PR #202).
- Vertical rate is read from the correct message bits (PR #203).
- A false preamble in noise no longer hides a real frame that starts just after it (PR #215).
- Surface position uses 90° CPR longitude zones and the correct track bits (PR #204).
- The web scope's "last seen" age no longer compares browser time with the server's monotonic clock (PR #209).

### Documentation
- Documented the optional data-source plan (PR #150), the `--gain` / `--timeout` options, and that `firstSeenMs` / `lastSeenMs` are monotonic milliseconds, not epoch time.
