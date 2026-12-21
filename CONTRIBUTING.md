# Contributing to lpt

## Getting started

```bash
git clone https://github.com/GageLawton/lpt.git
cd lpt
cmake -B build
cmake --build build
ctest --test-dir build
```

All unit tests should pass before you open a pull request.

| Test binary | What it covers |
|---|---|
| `test_crc` | CRC-24 Mode S checksum |
| `test_cpr` | CPR position decode (global + local) |
| `test_demod` | OOK bit demodulation |
| `test_modes` | Mode S frame parsing |
| `test_altitude` | Gillham altitude decode |
| `test_velocity` | TC 19 velocity (subtypes 1-4) + vertical rate |
| `test_callsign` | TC 1–4 callsign decode |
| `test_preamble` | ADS-B preamble detection |
| `test_mag` | IQ → magnitude conversion |
| `test_tracker` | Aircraft table upsert / expire |
| `test_cpr_cache` | CPR even/odd pairing and cache-purge rules (mirrors the predicates; does not run the DSP loop) |
| `test_server_utils` | JSON escaping, MIME types, aircraft-to-JSON |
| `test_server_traversal` | Static-file path-traversal rejection (starts a real httplib server on port 19876) |
| `test_ring_buffer` | SPSC ring buffer push/pop/overflow |
| `test_surface` | Surface position and track decode |
| `test_squawk` | DF5/21 squawk and ICAO address recovery |
| `test_iq_fixture` | Synthesized IQ capture through DSP and decoders |
| `test_readsb` | readsb JSON parsing and aircraft mapping |
| `test_net_source` | Internet polling against local fake providers |
| `test_e2e_decode` | Mode S frames, CRC rejection, callsign, position, altitude and velocity |

## Hardware-free development

You don't need an RTL-SDR dongle to contribute.

### Unit tests

Most decoder and DSP modules have a test binary. The current tests skip the RTL-SDR driver, the renderer and the dispatch loops in `main*.cpp`. Run the suite with the following command.

```bash
ctest --test-dir build
```

This covers CRC, CPR, preamble detection, demodulation, altitude, velocity, callsign, the tracker, the ring buffer and the server helpers — no hardware required. `librtlsdr` and `pkg-config` are not required to build or run the tests.

### Browser UI with sim data

For the production UI, follow the [README quick start](README.md#quick-start) and reload the browser after editing `web/*.jsx`. No rebuild is needed. The zero-filled replay shows an empty scope. Use a recorded IQ capture to see aircraft.

For design exploration, serve the separate prototype from the repository root with Python 3.

```sh
python3 -m http.server 8000 --bind 127.0.0.1 --directory design-files
```

Open <http://127.0.0.1:8000/>. The prototype uses `design-files/sim.jsx` and its own copy of the scope components. Edits in `web/` do not appear here. To work on the UI in `web/` with moving simulated traffic and no C++ build, run `node tools/mock-feed.mjs` and open <http://localhost:8080>.

## Project structure

For a deeper tour of the pipeline, threading, data model, and interfaces, read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

```
src/
  radio/      — RTL-SDR wrapper + SPSC ring buffer
  dsp/        — IQ magnitude, preamble detection, OOK demodulation
  decoder/    — Mode S parsing, CRC-24, CPR, altitude, velocity, callsign
  tracker/    — Aircraft state table (upsert / expire)
  renderer/   — SDL2 map + aircraft drawing (native lpt build only)
  web/        — SSE HTTP server for browser mode (lpt-web)
web/          — Browser UI (React/JSX, no build step required)
design-files/ — UI design mockups and browser prototypes with sim data
tests/        — Decoder, DSP, tracking and server tests
vendor/       — Vendored dependencies (httplib.h single-header HTTP server)
```

## Command-line options (lpt-web)

| Flag | Default | Description |
|------|---------|-------------|
| `--port N` | 8080 | HTTP server port |
| `--lat DEG` | 37.7749 | Receiver latitude |
| `--lon DEG` | -122.4194 | Receiver longitude |
| `--label STR` | HOME | Label shown on scope |
| `--gain N` | auto | RTL-SDR gain in tenths of dB (e.g. `496` = 49.6 dB) |
| `--timeout MS` | 60000 | Aircraft expiry window in milliseconds |
| `--replay FILE` | — | Replay a raw IQ capture instead of live hardware |

## ADS-B Type Code coverage

| TC | Content | Handler | Status |
|----|---------|---------|--------|
| 1–4 | Aircraft identification + emitter category | `decoder/callsign.cpp` | ✅ |
| 5–8 | Surface position (taxiing aircraft) | `decoder/surface.cpp` | ✅ |
| 9–18 | Airborne position, barometric altitude | `decoder/cpr.cpp` | ✅ global + local |
| 19 | Airborne velocity | `decoder/velocity.cpp` | ✅ subtypes 1–4 |
| 20–22 | Airborne position, GNSS altitude | `decoder/cpr.cpp` | ✅ |
| 28 | Emergency / priority status + squawk | `main-web.cpp` | ✅ sub-type 1 |
| 29 | Target state and status | — | ⬜ not implemented |
| 31 | Aircraft operational status | — | ⬜ not implemented |

Mode S Downlink Formats handled:

| DF | Content | Handler |
|----|---------|---------|
| 5 | Surveillance identity reply (Mode A squawk) | `main-web.cpp` |
| 17 | ADS-B extended squitter | `decoder/modes.cpp` |
| 18 | TIS-B extended squitter | `decoder/modes.cpp` |
| 21 | Comm-B identity reply (Mode A squawk) | `main-web.cpp` |

## Code style

- C++17; no exceptions, no RTTI.
- `static` for all translation-unit-local functions and globals.
- No heap allocation in hot paths (DSP thread); use stack arrays and pre-allocated vectors.
- Comments explain *why*, not *what*. One line maximum; omit if obvious from the code.
- Four-space indentation, no trailing whitespace.

## Opening a pull request

- Reference the related issue number in the PR description (e.g. `Closes #42`)
- Keep PRs focused — one issue per PR makes review faster
- Run `ctest --test-dir build` before opening and confirm all tests pass
- For frontend changes, test in the browser against `lpt-web` (files in `web/` are served directly)
- Add a line to `CHANGELOG.md` under "Unreleased" for user-visible changes
