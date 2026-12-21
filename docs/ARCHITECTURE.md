# lpt — Architecture

How lpt is put together. This describes the source tree as of the PR #148 layout (`src/`, `web/`, `tests/`). Paths are relative to the repo root. Where behaviour is planned rather than implemented it is marked **planned**.

> **Status note.** The DSP and decoder stages are under active verification against known-good vectors and captures. Numbers and layouts below describe what the code is designed to do; check the [CHANGELOG](../CHANGELOG.md) and open issues for fixes that have landed since.

---

## 1. What it is

`lpt` is a from-scratch ADS-B receiver and aircraft tracker in C++17. It reads raw IQ samples from an RTL-SDR dongle tuned to 1090 MHz, converts them to magnitude, finds Mode S preambles, slices bits, checks the CRC, and decodes Extended Squitter payloads (position, altitude, velocity, callsign, squawk, emergency) into an in-memory aircraft table. There is no GNU Radio and no dump1090: each DSP and decoding stage is hand-written so the receive chain is easy to read.

Two front-ends share that pipeline:

- **`lpt`** — a native SDL2 window showing a simple map.
- **`lpt-web`** — a headless HTTP server that pushes the aircraft table once a second over Server-Sent Events (SSE) to a React "CRT phosphor radar scope" in the browser.

A recorded IQ capture can be replayed (`--replay FILE`) in place of live hardware. `lpt-web` can instead poll a public API for already-decoded aircraft (`--source net`, see [INTERNET_FEED.md](INTERNET_FEED.md)); that source joins *after* the radio decoding stage, feeding the same aircraft table.

---

## 2. System context

```mermaid
flowchart LR
    ANT[1090 MHz antenna] --> SDR[RTL-SDR dongle<br/>RTL2832U]
    SDR -- "USB: interleaved uint8 I/Q<br/>2 MSPS = 4 MB/s" --> LIB[librtlsdr<br/>rtlsdr_read_async]
    FILE[(raw IQ capture file)] -. "--replay" .-> CORE
    NET[(Internet ADS-B API)] -. "decoded reports" .-> TBL
    LIB --> CORE["Shared core<br/>radio · dsp · decoder"]
    CORE --> TBL[tracker: aircraft table]
    TBL --> LPT["lpt (SDL2 window)"]
    TBL --> WEB["lpt-web (cpp-httplib, :8080)"]
    WEB -- "GET / and static files from ./web" --> BR[Browser]
    WEB -- "GET /events (SSE, 1 Hz JSON)" --> BR
    BR -- "POST /select/ICAO (placeholder)" --> WEB
```

The web UI currently loads React, Babel-standalone and web fonts from public CDNs (`web/index.html`), so the browser needs internet access even though the receiver does not. There is no frontend build step. (Vendoring these for offline use is tracked separately.)

---

## 3. Build targets and module map

`CMakeLists.txt` defines two executables plus the test binaries. Source lists are explicit (no globbing). `pkg-config`, librtlsdr and SDL2 are optional: RTL-SDR support is auto-detected and can be forced with `-DLPT_WITH_RTLSDR=ON|OFF` (which defines `LPT_WITH_RTLSDR` in the code). There is no shared library target: each executable and test compiles the `.cpp` files it needs.

| Target | Built when | Notes |
|---|---|---|
| `lpt` | RTL-SDR support on **and** SDL2 found via pkg-config | native map |
| `lpt-web` | always | without RTL-SDR support it runs with `--source net` or `--replay`; httplib is header-only in `vendor/` |
| `test_*` | always | see [§9](#9-testing-and-ci) |

| Module | Responsibility | Key functions / types |
|---|---|---|
| `src/types.h` | Shared POD types | `ModeSFrame`, `Aircraft`, `LatLon`, `TRAIL_MAX=100` |
| `src/radio/rtlsdr.*` | librtlsdr wrapper (device 0) | `rtlsdr_init(freq, rate, gain)`, `rtlsdr_start(cb)`, `rtlsdr_stop()`, `rtlsdr_close()` |
| `src/radio/ring_buffer.*` | Lock-free SPSC byte ring between radio and DSP threads | `rb_push` (all-or-nothing), `rb_pop`, `rb_available` |
| `src/dsp/mag.*` | IQ bytes → float magnitude | `iq_to_mag()` |
| `src/dsp/preamble.*` | Preamble correlator | `preamble_search()` |
| `src/dsp/demod.*` | OOK/PPM bit slicer | `demod_ook()`, `demod_frame()` |
| `src/decoder/crc.*` | CRC-24, polynomial 0xFFF409 | `modes_crc`, `modes_crc_valid` |
| `src/decoder/modes.*` | Frame validation; DF/TC/ICAO extraction | `modes_parse`, `modes_df`, `modes_tc` |
| `src/decoder/cpr.*` | CPR position decode | `cpr_decode_global`, `cpr_decode_local` |
| `src/decoder/altitude.*` | AC-field altitude | `altitude_decode_gillham` |
| `src/decoder/velocity.*` | TC 19 subtypes 1–4 | `velocity_decode` |
| `src/decoder/callsign.*` | TC 1–4 identification | `callsign_decode` |
| `src/decoder/surface.*` | TC 5–8 surface position | `surface_decode` |
| `src/decoder/squawk.h` | DF5/21 identity field, address recovery, Mode A code | `modes_id_field`, `modes_ap_icao`, `decode_mode_a` |
| `src/source/*` | Data-source interface (`source.h`), IQ replay and RTL-SDR sources (`iq_source.*`), internet polling (`net_source.*`), readsb JSON mapping (`readsb.*`, `json.*`); `lpt-web` only | `NetSource`, `readsb_parse`, `readsb_apply` |
| `src/tracker/aircraft_table.*` | Global `unordered_map<icao, Aircraft>` | `table_upsert`, `table_lookup`, `table_expire`, `table_for_each` |
| `src/renderer/*` | SDL2 window, projection, grid, range rings, aircraft glyphs | native `lpt` only |
| `src/web/server.*` | HTTP routes + SSE producer | `ServerConfig`, `WebStats`, `server_run`, `server_stop` |
| `src/web/server_utils.h` | Header-only helpers (testable without a server) | `mime_for`, `json_escape`, `aircraft_to_json` |
| `src/main.cpp` | `lpt` entry: CLI, threads, DSP loop, SDL render loop | |
| `src/main-web.cpp` | `lpt-web` entry: CLI, threads, DSP/decoder dispatch, stats | |
| `web/` | Browser UI (React 18 UMD + in-browser Babel) | `live.jsx`, `scope-classic.jsx`, `scope-shared.jsx`, `tweaks-panel.jsx`, `app-classic.jsx` |
| `design-files/` | Design prototypes with a simulated fleet | `sim.jsx`, scope variants |
| `vendor/httplib.h` | cpp-httplib (vendored, MIT) | |

The DSP/dispatch loop (`dsp_thread_fn`) currently exists in both `main.cpp` and `main-web.cpp`; `lpt-web` has the fuller dispatch (squawk, surface, GNSS altitude, TC 28, gain, timeout, stats). Consolidating into a shared module is the intended direction.

---

## 4. End-to-end data flow

### 4.1 Key numbers

| Quantity | Value |
|---|---|
| Centre frequency | 1 090 000 000 Hz |
| Sample rate | 2 000 000 S/s (0.5 µs per sample) |
| Sample format | interleaved uint8 I,Q (2 bytes/sample → 4 MB/s) |
| Gain | `-1` = tuner auto + RTL AGC; otherwise manual, in tenths of a dB (`--gain`) |
| Ring buffer | 2²² B = 4 MiB (≈ 1 s of samples) |
| DSP chunk | 262 144 B = 131 072 magnitude samples ≈ 65.5 ms |
| Preamble | 8 µs = 16 samples; pulses at samples 0, 2, 7, 9 |
| Demodulator | 2 samples per bit; frame length chosen from the DF (DF ≥ 16 → 112 bits, otherwise 56) |
| Bit period (ADS-B spec) | 1 µs = 2 samples at 2 MSPS (PPM, two 0.5 µs chips) |
| Frame sizes | short 56 bits / 7 B, long 112 bits / 14 B |
| SSE cadence | one event per second per connected client |
| Replay pacing | 262 144 B per 130 ms (≈ 0.5× real time), loops at EOF |

### 4.2 Pipeline and threads

```mermaid
sequenceDiagram
    participant USB as librtlsdr (radio thread)
    participant RB as RingBuffer (4 MiB SPSC)
    participant DSP as dsp_thread_fn
    participant TBL as aircraft_table (+ g_table_mutex)
    participant SSE as httplib worker (per SSE client)
    participant UI as Browser (EventSource)

    USB->>RB: radio_cb → rb_push(~256 KiB)<br/>(drop buffer + bufOverflows++ if full)
    loop while running
        DSP->>RB: rb_pop(≤262 144 B)
        DSP->>DSP: iq_to_mag → preamble_search → demod_ook → pack bytes
        alt DF5 / DF21
            DSP->>DSP: ICAO = CRC(payload) XOR AP
            DSP->>TBL: lock; lookup → squawk (existing tracks only)
        else other DF
            DSP->>DSP: modes_parse (CRC==0) else crcFail++
            DSP->>TBL: lock; upsert(icao); dispatch on TC
        end
        DSP->>TBL: ~1 s: stats → WebStats atomics; table_expire(timeout)
    end
    loop every 1 s
        SSE->>TBL: lock; table_for_each → aircraft_to_json
        SSE->>UI: "data: {receiver, stats, planes[], partialPlanes[]}"
    end
```

Cross-thread rules:

- **Radio → DSP:** lock-free SPSC ring with acquire/release ordering. `rb_push` is all-or-nothing: if a USB buffer does not fit, the whole buffer is dropped and `bufOverflows` is incremented.
- **DSP → consumers:** one global `std::mutex g_table_mutex` guards the aircraft table. The DSP thread takes it per decoded frame; the SSE handler takes it per snapshot; the `lpt` render loop takes it per frame.
- **Stats:** `WebStats` fields are individual atomics, written about once a second by the DSP thread and read by the SSE handler.

Each chunk is processed independently (no overlap between chunks). When a candidate frame is rejected, the scan resumes one sample after its preamble, so a false preamble in noise cannot hide a real one just after it.

---

## 5. Decoding layer

### 5.1 DF / TC coverage

| DF / TC | Content | `lpt-web` | `lpt` |
|---|---|---|---|
| DF17 | ADS-B Extended Squitter | yes | yes |
| DF18 | TIS-B / ADS-R | handled like DF17 (CF field ignored) | same |
| DF5 / DF21 | Surveillance identity reply (squawk) | address/parity recovery; updates **existing** tracks only | no |
| DF11 | All-call reply | not tracked (frames that yield no ICAO address are dropped) | same |
| DF0/4/16/20 | Altitude replies, ACAS, Comm-B | not decoded | no |
| TC 1–4 | Identification | callsign + emitter category `(TC<<3)\|CA` | callsign only |
| TC 5–8 | Surface position | local CPR, MOV → knots, track | no |
| TC 9–18 | Airborne position, barometric altitude | global/local CPR + altitude | yes |
| TC 19 | Airborne velocity, subtypes 1–4 | ground speed/track (ST1/2) or heading/airspeed (ST3/4); vertical rate | yes |
| TC 20–22 | Airborne position, GNSS height | CPR + metres → feet | no |
| TC 28 ST1 | Emergency / priority status + squawk | `emergency_state` 0–6 + squawk | no |
| TC 23–27, 29, 31 | Test, target state, operational status | ignored | ignored |

### 5.2 CRC

Bitwise CRC-24 with generator 0xFFF409 over the full frame; a frame is valid when the remainder is zero. There is no error correction (1- or 2-bit fix-up) yet. For DF5/21, the address is recovered as `crc(first n-3 bytes) XOR last 3 bytes` and used only if that ICAO is already in the table, so noise cannot create tracks. `crcFailLastSec` counts frames rejected by `modes_parse`; it includes false preamble hits, so it reads as "rejected candidates" rather than a pure CRC-error rate.

### 5.3 CPR position

- A per-aircraft cache holds the last even and odd raw 17-bit lat/lon with timestamps. Entries are purged periodically when stale.
- **Global decode** runs when both halves exist and are at most 10 s apart, with the NL-zone consistency check between the two latitudes.
- **Local decode** is the fallback; the reference is the aircraft's last position if known, otherwise the receiver `--lat/--lon`, with a plausibility gate on distance from the reference.
- Surface positions (TC 5–8) use local decode only.

### 5.4 Altitude, velocity, callsign, surface, squawk

- **Altitude:** the 12-bit airborne AC field goes to `altitude_decode_gillham` (Q=1: the other 11 bits are N, altitude = 25N − 1000 ft; Q=0: Gillham Gray code); invalid returns `INT32_MIN`. TC 20–22 carry GNSS height in metres, converted to feet.
- **Velocity (TC 19):** subtypes 1/2 give east-west and north-south components → speed and track; 3/4 give magnetic heading (when valid) and airspeed. Vertical rate is in 64 ft/min units with a sign bit.
- **Callsign:** 6-bit ICAO character set, 8 characters, trailing spaces stripped.
- **Surface:** position uses 90° CPR longitude zones; MOV code mapped to knots via a piecewise table; track used only when its status bit is set.
- **Squawk / emergency:** the 13-bit ID field is de-interleaved into a four-digit code stored as a decimal `uint16` (7700 is stored as 7700). Sources are DF5/21 and TC 28 ST1. `emergency_state` holds the TC 28 emergency code.

---

## 6. Aircraft state model

`struct Aircraft` (`src/types.h`) is value-initialised on insert:

| Field | Type / unit | Set by |
|---|---|---|
| `icao` | uint32, 24-bit | insert |
| `callsign[9]` | char, 8 + NUL | TC 1–4 |
| `emitter_cat` | uint8, `(TC<<3)\|CA`, 0 = unknown | TC 1–4 (web build) |
| `squawk` | uint16 decimal, 0 = unset | DF5/21, TC 28 |
| `emergency_state` | uint8 0–6 (none, general, medical, min fuel, no radio, hijack, downed) | TC 28 |
| `lat`, `lon` | double, degrees | CPR / surface |
| `altitude_ft` | int32 | TC 9–18 (barometric), 20–22 (GNSS) |
| `groundspeed_kt` | float; ground speed, or airspeed for ST3/4, or surface MOV | TC 19, TC 5–8 |
| `heading_deg` | float 0–360; track or magnetic heading | TC 19, TC 5–8 |
| `vert_rate_fpm` | int32 | TC 19 |
| `first_seen_ms`, `last_seen_ms` | uint64, `steady_clock` ms | upsert |
| `last_position_ms` | uint64, 0 = never | position decode |
| `msgs_rx` | uint32 | upsert, DF5/21 |
| `position_valid` | bool; latches true on first fix | CPR / surface |
| `trail[100]`, `trail_head`, `trail_len` | circular buffer of `LatLon` | each position decode |

**Lifecycle**

1. **Create:** `table_upsert(icao, now)` on any CRC-valid non-DF5/21 frame. DF5/21 never create tracks.
2. **Update:** under `g_table_mutex`; each decode overwrites its fields. Only position has its own timestamp.
3. **Staleness:** position freshness is exposed as `posAgeMs`; other fields keep their last value.
4. **Expiry:** `table_expire(now, timeout)` removes entries whose `last_seen_ms` is older than the timeout. `lpt-web` runs it about once a second with `--timeout` (default 60 000 ms); `lpt` uses a fixed 60 000 ms.
5. **Trails:** one point per position fix, serialized oldest-first; the UI shows 5–100.
6. **SSE visibility:** `planes` holds entries with `position_valid`. `partialPlanes` holds those without a fix that have a squawk, emergency, or callsign. Entries with nothing useful yet are not sent.

---

## 7. Interfaces

### 7.1 CLI

Parsing is a hand-rolled loop; every value flag needs a following argument, otherwise "Unknown option" and exit 1.

| Flag | `lpt` | `lpt-web` | Default |
|---|---|---|---|
| `--lat DEG` | map centre + CPR reference | same | 37.7749 |
| `--lon DEG` | same | same | -122.4194 |
| `--label STR` | printed only | `receiver.label` in SSE | HOME |
| `--replay FILE` | IQ file instead of hardware | same | — |
| `--port N` | — | HTTP port | 8080 |
| `--gain N` | — (auto) | tenths of dB, e.g. 496 | auto |
| `--timeout MS` | — (60 000 fixed) | aircraft expiry | 60000 |
| `--help` | usage | usage | — |

`lpt-web` serves from the relative path `web/`, so it must be started from the repo root. `--source rtlsdr|replay|net` selects the data source (`--replay` implies `replay`; default `rtlsdr`, or `net` without RTL-SDR support); the `--net-*` options are in [INTERNET_FEED.md](INTERNET_FEED.md). **Planned:** a `--web-dir` flag.

### 7.2 HTTP routes (`src/web/server.cpp`)

| Method + path | Behaviour |
|---|---|
| `GET /` | `web/index.html` |
| `GET /events` | `text/event-stream`; one `data:` frame per second until the client disconnects |
| `POST /select/{hex}` | Returns `ok`; no server-side effect (placeholder) |
| `GET /{path}` | Static file from `web/`; 400 if the path contains `..`; MIME for `.html/.css/.js/.jsx`, otherwise `application/octet-stream` |

The server binds `0.0.0.0` with no authentication, CORS, or TLS; run it on trusted networks only. Each open SSE connection occupies one httplib worker thread.

### 7.3 SSE event schema

Each event is `data: <json>\n\n`.

| Path | Type | Notes |
|---|---|---|
| `receiver.lat`, `receiver.lon` | number | degrees, from CLI |
| `receiver.label` | string | JSON-escaped |
| `stats.source` | string | `rtlsdr`, `replay` or `net` |
| `stats.linkUp` | bool | false while the latest internet poll has not succeeded; not yet read by the browser |
| `stats.provider` | string or null | internet provider name |
| `stats.pollAgeMs` | integer or null | ms since last successful poll |
| `stats.msgsTotal` | integer | cumulative accepted frames |
| `stats.msgsLastSec` | integer | frames in the last ~1 s window (`net`: aircraft records per second averaged over the poll interval, 0 when the link is down) |
| `stats.crcFailLastSec` | integer | `modes_parse` rejects in the last window; this and the two `buf*` fields are null for `net` |
| `stats.uptimeSec` | number | seconds since start |
| `stats.bufOverflows` | integer | ring-push failures since start |
| `stats.bufFillPct` | integer 0–100 | ring fill when sampled |
| `planes[]`, `partialPlanes[]` | arrays of aircraft objects | fields below |
| `.icao` | string | six uppercase hex digits |
| `.cs` | string | callsign, `""` if unknown |
| `.lat`, `.lon` | number | degrees; 0 when there is no fix (partials) |
| `.posValid` | bool | |
| `.alt` | integer | feet |
| `.spd` | number | knots (ground speed, airspeed for ST3/4, or surface MOV) |
| `.hdg` | number | degrees (track, or magnetic heading for ST3/4) |
| `.vs` | integer | ft/min, positive = climb |
| `.msgsRx` | integer | |
| `.firstSeenMs`, `.lastSeenMs` | integer | server `steady_clock` ms (monotonic, **not** Unix epoch); useful for sorting and differences only |
| `.lastSeenAgeMs` | integer | ms since the aircraft's last message, computed by the server; use this for "last seen" |
| `.posAgeMs` | integer | ms since last fix; 0 if never |
| `.cat` *(optional)* | integer | `(TC<<3)\|CA`; omitted when 0 |
| `.sqk` *(optional)* | string, 4 digits | omitted when 0 |
| `.emrg` *(optional)* | integer 1–6 | omitted when 0 |
| `.trail` | array of `{lat,lon}` | oldest first, ≤ 100 |

Unknown numeric values are currently sent as `0` rather than `null`.

---

## 8. Frontend (`web/`)

`index.html` loads React 18 (UMD) and Babel-standalone, then five `text/babel` scripts in order: `live.jsx` → `scope-shared.jsx` → `scope-classic.jsx` → `tweaks-panel.jsx` → `app-classic.jsx`. Modules share state through `window` globals rather than ES imports.

```mermaid
flowchart LR
    ES["EventSource('/events')"] --> SIM["LPTSim singleton (live.jsx)<br/>planes, partialPlanes, stats,<br/>msgRateHistory, freshMs"]
    SIM -- "notify()" --> HOOK["useLPT(fps)"]
    HOOK --> SC["ScopeClassic"]
    TW["App + useTweaks + TweaksPanel"] -- "LPT_KNOBS / lpt-knobs event" --> KN[useKnobs]
    TW -- "CSS vars --lpt-* / lpt-palette event" --> PAL[usePalette]
    KN --> SC
    PAL --> SC
    SC --> SVG["SVG scope: rings, sweep, trails, plane glyphs, data tags"]
    SC --> SB["Sidebar: stats, message-rate trace, IN RANGE + CONTACT lists, selected panel"]
```

- **`live.jsx`** is the SSE client. It exposes the same API shape as the simulator in `design-files/sim.jsx` (`planes`, `partialPlanes`, `stats`, `RECEIVER`, `subscribe`, `setSelected`, `getSelected`), so the scope components run unchanged on live or simulated data. It records `freshMs` when `msgsRx` advances (ping flash), keeps an 80-sample message-rate history, reconnects 3 s after an error, and holds the equirectangular projection helper.
- **`ScopeClassic`** is a fixed 1280×800 artboard letterbox-scaled to the window: five range rings, a sweep, trails, an altitude filter, optional centre-on-selected, and a one-minute heading vector.
- **`scope-shared.jsx`** holds glyphs, data tags, range rings, compass rose, the palettes and the `usePalette`/`useKnobs` hooks.

**Tweaks panel**

| Section | Control | Range / default |
|---|---|---|
| Palette | phosphor `#39ff14` / amber `#ffb300` / white `#e8e8e8`; Glow | glow 0–2, 1 |
| CRT | Scanlines; Vignette; Sweep period | 0–1 (0.6); 0–1 (0.85); 4–30 s (12) |
| Scope | Ring spacing; Centre on selected | 5–100 NM (20); off |
| Filters | Alt min / max | 0–60 000 ft |
| Tracks | Trail points | 5–100 (20) |
| Export | Download CSV | — |

**`tools/mock-feed.mjs`** (Node, no dependencies) serves `web/` and streams deterministic `/events` data for UI work without a receiver or a C++ build: `node tools/mock-feed.mjs [--port 8080]`.

**`design-files/`** holds design-tool prototypes (React development builds, an artboard canvas, `sim.jsx` with a 17-aircraft simulated fleet around KSFO, three scope variants: A Classic CRT, B glass-cockpit MFD, C wireframe ATC). Production `web/` adopted variant A and has since diverged from the prototype copy, so edits to `web/` are not reflected in `design-files/`.

---

## 9. Testing and CI

Tests are plain `assert`-based executables registered with CTest (no framework). Asserts are active because no `CMAKE_BUILD_TYPE` is set; a Release build would compile them out.

| Test | Covers |
|---|---|
| `test_crc` | CRC-24 |
| `test_modes` | frame parse, DF/TC/ICAO |
| `test_cpr` | global + local CPR |
| `test_cpr_cache` | mirrors the cache's pairing/purge predicates (does not run `dsp_thread_fn`) |
| `test_altitude` | altitude decode |
| `test_velocity` | TC 19 subtypes 1–4, vertical rate |
| `test_callsign` | callsign decode |
| `test_preamble` | preamble detection |
| `test_demod` | OOK demodulation |
| `test_mag` | IQ → magnitude |
| `test_ring_buffer` | push/pop/overflow/wrap |
| `test_tracker` | table upsert/expire |
| `test_server_utils` | JSON escape, MIME, `aircraft_to_json` |
| `test_server_traversal` | static-file path-traversal handling, against a real httplib server on port 19876 |
| `test_readsb` | readsb JSON parsing and aircraft mapping |
| `test_surface` | surface position and track decode |
| `test_squawk` | DF5/21 squawk and address recovery |
| `test_e2e_decode` | hex frame → parse → decoders |
| `test_iq_fixture` | synthesized 2 MSPS IQ (`tests/data/sample.cu8`) → magnitude → preamble → demod → CRC/AP → decoders; its scan loop mirrors `main-web.cpp` rather than calling it |
| `test_net_source` | internet polling against local fake providers: API key not sent to redirect targets, message rate 0 on failure |

Not covered by tests: `main*.cpp` dispatch, `server.cpp` SSE output, `rtlsdr.cpp`, the SDL renderer, and the frontend.

**CI** (`.github/workflows/ci.yml`, on push and pull requests to `main`):

| Job | Does |
|---|---|
| `format` | `clang-format --dry-run --Werror` over `src/` and `tests/` |
| `build-and-test` | builds both binaries and tests, runs `ctest`, runs `clang-tidy` (warnings, not errors) |
| `coverage` | coverage build, lcov, Codecov upload |
| `asan` | ASan + UBSan build and `ctest` |

---

## 10. Concurrency and lifecycle

| Thread | `lpt` | `lpt-web` |
|---|---|---|
| main | SDL init, then render loop (~10 Hz) and expiry | `server_run()` blocks in `httplib::listen` |
| radio | `rtlsdr_start(radio_cb)` (blocks in `rtlsdr_read_async`), or the replay reader | same |
| dsp | `dsp_thread_fn` | `dsp_thread_fn` + stats + expiry |
| watcher | — | polls the signal flag every 100 ms, then `server_stop()` |
| httplib pool | — | one worker per HTTP connection; SSE clients hold theirs |

**Startup (`lpt-web`):** parse CLI → `rb_init` → install `SIGINT`/`SIGTERM` handlers (they only set a flag) → start DSP thread → start watcher → open device or replay file → `server_run`. If the device cannot be opened it stops the threads and exits 1.

**Shutdown:** a signal (or closing the `lpt` window) sets `g_running=false`; `lpt-web`'s watcher calls `server_stop()`; `rtlsdr_stop()` unblocks the radio thread; the device is closed; radio and DSP threads are joined.

**Portability:** signal handling uses POSIX `sigaction`, so both binaries currently target Linux/macOS. Windows would need different signal handling and socket setup.

**Shared state:** the table, device, callback, server handle and CPR cache are file-statics, so there is exactly one pipeline per process.

---

## 11. Planned direction

- **Shared decode core:** extract the dispatch from the two `main` files into one module and link it from both binaries and the tests.
- **Deployability:** `--web-dir` / `--bind` flags, vendored frontend assets for offline use, a documented clock for time fields.
- **Decode quality:** frame overlap across chunk boundaries, CRC error correction; validation against off-air recordings.
