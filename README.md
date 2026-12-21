# lpt — ADS-B Plane Tracker

Real-time aircraft tracking in C++ with selectable data sources. The project is designed to support both decoded aircraft data pulled from an internet service and live ADS-B reception with an RTL-SDR dongle. It also supports replaying a recorded radio capture for development and testing. The radio path is written from scratch: no GNU Radio, no dump1090.

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE) [![CI](https://github.com/GageLawton/lpt/actions/workflows/ci.yml/badge.svg)](https://github.com/GageLawton/lpt/actions/workflows/ci.yml) [![codecov](https://codecov.io/gh/GageLawton/lpt/branch/main/graph/badge.svg)](https://codecov.io/gh/GageLawton/lpt)

---

## Quick start

On Debian or Ubuntu, run these commands to build and launch the browser scope without a receiver or a recording.

```sh
sudo apt-get update
sudo apt-get install git cmake g++
git clone https://github.com/GageLawton/lpt.git
cd lpt
cmake -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/lpt-web --replay tests/data/sample.cu8
```

Open <http://localhost:8080>. `tests/data/sample.cu8` is a short synthesized 2 MS/s capture of known Mode S frames, replayed in a loop: KLM1023, EZY85MH and four other aircraft, no dongle needed. The one with an airborne position (40621D, FL380) is over the Netherlands, so add `--lat 52.3 --lon 4.7` to center the scope near it. The browser loads React and Babel from a CDN. Start `lpt-web` from the repository root so it can find `web/`. Press Ctrl+C to stop the server.

`librtlsdr` and `pkg-config` are not needed for this. To use a dongle, install them (`sudo apt-get install pkg-config librtlsdr-dev`) before running `cmake`.

For real traffic, replace `tests/data/sample.cu8` with a raw IQ recording from a 1090 MHz receiver (interleaved unsigned 8-bit I/Q at 2 MS/s). The repository includes no off-air recording. With a configured dongle you can record a sample using `rtl_sdr -f 1090000000 -s 2000000 -g 40 my-capture.bin`, or omit `--replay` to listen live.

### Platform support

| Platform | Status |
|---|---|
| Linux | Supported (CI runs on Ubuntu) |
| macOS | Expected to work with Homebrew `librtlsdr`, `sdl2` and `pkg-config`. CI runs on Linux only. |
| Windows | Native builds are unsupported. Signal handling uses POSIX `sigaction` and the HTTP server needs `ws2_32`. Use WSL2 or a Linux machine. |

---

## Overview

lpt is intended to let the user choose where aircraft data comes from:

- **Internet feed (planned):** request already-decoded aircraft data from a compatible ADS-B data service. This mode needs an internet connection but no radio receiver. The provider and its API/terms still need to be selected.
- **RTL-SDR receiver:** receive 1090 MHz ADS-B signals locally and decode them in the project's C++17 pipeline. This mode needs a compatible USB dongle and antenna, but not an internet connection.
- **IQ replay:** read a saved radio capture through the same decoder, for development and testing without live reception.

Whichever live source is selected, the design feeds a common aircraft-state table and then the existing displays. The internet source provides decoded aircraft reports, so it joins after the radio decoding stage; it does not pretend to provide raw IQ or pass through the local Mode S decoder.

The current code implements the RTL-SDR path and IQ replay, but neither is yet verified against real hardware or known-good captures (see the status table). The internet-feed adapter and the `--source` selection flag are design goals and are not implemented yet. Today `lpt` and `lpt-web` use RTL-SDR by default and IQ replay when `--replay FILE` is given.

### Proposed data flow

```text
RTL-SDR receiver or IQ replay                 Internet ADS-B service (planned)
      │  raw IQ bytes (uint8, 2 MSPS)                      │
      ▼                                                    │
 IQ → magnitude        (dsp/mag)                           │
 Preamble detection    (dsp/preamble)                      │
 OOK demodulation      (dsp/demod, 56 or 112 bits)         │
 Mode S parser + CRC   (decoder/modes, decoder/crc)        │
      │                                                    │
 Payload decoders                                          │
  ├─ CPR → lat/lon      (decoder/cpr)                      │
  ├─ Altitude           (decoder/altitude)                 │
  ├─ Velocity           (decoder/velocity)                 │
  ├─ Callsign           (decoder/callsign)                 │
  ├─ Surface position   (decoder/surface, TC 5–8)          │
  └─ Squawk / emergency (DF5/21 and TC 28, main-web.cpp)   │
      │                                            Provider adapter
      │                                            (decoded reports)
      └──────────────────────┬─────────────────────────────┘
                             ▼
              Aircraft state table (tracker/aircraft_table)
                  ┌──────────┴───────────┐
                  ▼                      ▼
       SDL2 map (renderer)     HTTP + SSE server (web/server)
              lpt                  lpt-web → browser scope
```

The native `lpt` binary handles DF17/18 airborne position, velocity and callsign. The web version also handles surface position, GNSS altitude, DF5/21 squawk and TC 28 emergency status.

The initial source-selection design is **one source at a time**, chosen with a planned `--source rtlsdr|replay|net` flag (today `--replay FILE` is the only selector). Both live sources should expose the same normalized aircraft fields to the tracker and displays. A provider adapter will translate the chosen service's response into that shared state. This keeps the UI independent of the source and leaves room for a later combined-source mode if needed.

## Data-source plan

| Source | What it supplies | Requirements | Status |
| --- | --- | --- | --- |
| Internet ADS-B service | Already-decoded aircraft reports | Internet connection; a compatible service and its access terms | Planned |
| RTL-SDR | Raw 1090 MHz radio samples, decoded by lpt | RTL2832U-compatible USB dongle and antenna | Implemented, not yet hardware-verified |
| IQ replay | Recorded raw radio samples, decoded by lpt | Capture file | Implemented, not yet verified against known-good captures |

For internet mode, the source adapter will be responsible for fetching and parsing the provider's data, handling unavailable/stale responses, and mapping fields such as aircraft identifier, position, altitude, speed, heading, vertical speed, and last-update time into the common aircraft state. The specific provider, credentials (if any), refresh interval, and geographic query options remain to be chosen. Internet-feed use is subject to provider availability, rate limits, and terms.

## Hardware setup (RTL-SDR mode only)

No SDR hardware is needed at runtime for internet-feed mode or IQ replay. Nor are `librtlsdr` or `pkg-config` needed at build time: `lpt-web` and the tests build without them (`lpt-web` then needs `--replay`). For live local reception, any RTL2832U-based USB dongle should work. Well-tested options:

- **RTL-SDR Blog V3 / V4** — good sensitivity, 1090 MHz SMA connector
- **Nooelec NESDR Smart** — budget option
- **Generic DVB-T sticks** — may work, but tend to be noisier

A 1090 MHz bandpass filter and antenna can improve range. A quarter-wave monopole (~6.9 cm wire) on a ground plane is a basic option; a dedicated ADS-B antenna can improve coverage.

### Linux driver install

```sh
sudo apt-get install librtlsdr-dev rtl-sdr
```

### udev rules (run without sudo)

Create `/etc/udev/rules.d/rtl-sdr.rules`:

```text
SUBSYSTEM=="usb", ATTRS{idVendor}=="0bda", ATTRS{idProduct}=="2832", GROUP="plugdev", MODE="0664"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0bda", ATTRS{idProduct}=="2838", GROUP="plugdev", MODE="0664"
```

Then reload and add your user to `plugdev`:

```sh
sudo udevadm control --reload-rules
sudo usermod -aG plugdev $USER
```

Log out and back in for the group change to take effect.

### Blacklist the DVB-T kernel module

The generic DVB-T driver can claim the device and prevent rtl-sdr from opening it:

```sh
echo 'blacklist dvb_usb_rtl28xxu' | sudo tee /etc/modprobe.d/blacklist-rtl.conf
sudo modprobe -r dvb_usb_rtl28xxu
```

### Verify the dongle is detected

```sh
rtl_test -t
```

Expected output includes: `Found 1 device(s)`.

## Dependencies

- CMake 3.16+ and a C++17 compiler
- `pkg-config` and `librtlsdr` (optional) for live RTL-SDR reception; auto-detected, or forced with `-DLPT_WITH_RTLSDR=ON|OFF`
- SDL2 for the native `lpt` map (which also needs RTL-SDR support)

## Web display (lpt-web)

The project includes a browser-based aircraft scope served locally by `lpt-web`. It streams the current aircraft state to the browser using Server-Sent Events (SSE). Once the internet adapter is implemented, this same display is intended to work with either live source.

### Build

```sh
cmake -B build
cmake --build build --target lpt-web
```

### Run

Run from the repository root to serve the files in `web/`.

```sh
./build/lpt-web [OPTIONS]
```

Current options:

- `--port N` — HTTP server port (default: 8080)
- `--lat DEG` — receiver latitude in decimal degrees (default: 37.7749)
- `--lon DEG` — receiver longitude in decimal degrees (default: -122.4194)
- `--label STR` — receiver label shown on the scope header (default: HOME)
- `--gain N` — RTL-SDR gain in tenths of a dB, e.g. `496` = 49.6 dB (default: auto AGC)
- `--timeout MS` — aircraft expiry window in milliseconds (default: 60000)
- `--replay FILE` — replay a raw IQ capture instead of using live hardware
- `--help` — print help and exit

Planned: `--source rtlsdr|replay|net` to select the data source explicitly.

Open `http://localhost:<port>` in a browser.

`lpt-web` streams decoded aircraft data from the C++ ADS-B processing pipeline to a browser-based CRT scope using Server-Sent Events (SSE). The pipeline includes RTL-SDR signal capture, DSP processing, Mode S decoding, aircraft tracking, and live browser rendering. For module-by-module detail, thread model, and the full SSE schema, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### SSE event format

`lpt-web` pushes one JSON object per second to the `/events` endpoint. The browser-facing aircraft format is intended to remain the same regardless of the selected data source.

```json
{
  "receiver": { "lat": 37.7749, "lon": -122.4194, "label": "HOME" },
  "stats": {
    "msgsTotal": 14523,
    "msgsLastSec": 42,
    "crcFailLastSec": 3,
    "uptimeSec": 347.0,
    "bufOverflows": 0,
    "bufFillPct": 4
  },
  "planes": [
    {
      "icao": "A1B2C3",
      "cs": "UAL123",
      "lat": 37.6213,
      "lon": -122.3790,
      "posValid": true,
      "alt": 8500,
      "spd": 210.5,
      "hdg": 275.0,
      "vs": -640,
      "msgsRx": 17,
      "firstSeenMs": 12000,
      "lastSeenMs": 259000,
      "lastSeenAgeMs": 100,
      "posAgeMs": 850,
      "trail": [{ "lat": 37.6200, "lon": -122.3750 }]
    }
  ],
  "partialPlanes": [
    {
      "icao": "D4E5F6",
      "cs": "DLH456",
      "posValid": false,
      "sqk": "2200",
      "msgsRx": 3,
      "trail": []
    }
  ]
}
```

| Field | Type | Description |
| --- | --- | --- |
| `receiver.lat/lon` | float | Configured receiver position in degrees |
| `stats.msgsLastSec` | int | Mode S frames decoded in the last second |
| `stats.crcFailLastSec` | int | Frames that failed CRC in the last second |
| `stats.uptimeSec` | float | Seconds since `lpt-web` started |
| `stats.bufOverflows` | int | Ring-buffer overflows since startup |
| `stats.bufFillPct` | int | Ring-buffer fill level, 0–100 |
| `planes[].alt` | int | Altitude in feet |
| `planes[].spd` | float | Speed in knots. Usually ground speed, or indicated or true airspeed for velocity subtypes 3 and 4. Surface speed is estimated from the movement code. |
| `planes[].hdg` | float | Degrees from 0 to 360. Ground track relative to true north, or magnetic heading for velocity subtypes 3 and 4. |
| `planes[].vs` | int | Vertical speed in feet/minute (positive = climbing) |
| `planes[].firstSeenMs`, `planes[].lastSeenMs` | int | Monotonic milliseconds since boot (steady clock), not Unix epoch time; `lastSeenMs` remains available for sorting |
| `planes[].lastSeenAgeMs` | int | Milliseconds since the aircraft's most recent message, computed by the server |
| `planes[].posAgeMs` | int | Milliseconds since last successful position decode |
| `planes[].trail` | array | Recent position fixes, oldest first |
| `partialPlanes` | array | Aircraft heard via callsign/squawk/emergency only — no position fix yet |
| `planes[].cat` | optional int | Emitter category `(TC << 3) \| CA`, e.g. 35 = TC 4, CA 3 (omitted when zero) |
| `planes[].sqk` | optional string | Mode A squawk, four digits (omitted when zero) |
| `planes[].emrg` | optional int | Emergency states are 1 general, 2 medical, 3 minimum fuel, 4 no radio, 5 unlawful interference and 6 downed aircraft. Zero is omitted. |

## Native display (lpt)

The SDL2 build renders a live map directly on the desktop. The design goal is for it to consume the same normalized aircraft state as `lpt-web`. CMake builds `lpt` when `pkg-config` finds both `librtlsdr` and SDL2.

```sh
sudo apt-get install libsdl2-dev   # Debian/Ubuntu, in addition to the web dependencies
cmake -B build
cmake --build build --target lpt
```

```sh
./build/lpt [OPTIONS]
```

Current options:

- `--lat DEG` — receiver latitude in decimal degrees (default: 37.7749)
- `--lon DEG` — receiver longitude in decimal degrees (default: -122.4194)
- `--label STR` — receiver label (default: HOME)
- `--replay FILE` — replay a raw IQ capture instead of using live hardware
- `--help` — print help and exit

## Screenshots

![CRT phosphor scope mock-up](docs/screenshot.png)

*This design mock-up shows a simulated fleet. A screenshot from a verified receiver is still pending.*

## License

MIT. The vendored HTTP server [cpp-httplib](https://github.com/yhirose/cpp-httplib) (`vendor/httplib.h`) is also MIT-licensed. Copyright © 2026 Yuji Hirose.
