# Changelog

All notable changes to lpt are documented here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Added
- `lpt-web` browser scope served over SSE, with `partialPlanes` (aircraft heard by callsign/squawk/emergency only), receiver-health stats and palette options (PR #146, #148).
- Decoders for surface position (TC 5–8), GNSS altitude (TC 20–22), DF5/21 squawk and TC 28 emergency status (PR #146).
- CI: format, build/test, coverage and ASan/UBSan jobs (PR #146, #148).
- `CHANGELOG.md`, README quick start and platform-support table, and `docs/` documentation.

### Changed
- Source tree reformatted with `clang-format` (PR #148).

### Documentation
- Documented that `librtlsdr` and `pkg-config` are needed at build time, the `--gain` / `--timeout` options, and that `firstSeenMs` / `lastSeenMs` are monotonic milliseconds, not epoch time.
