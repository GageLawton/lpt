# lpt — ADS-B Plane Tracker

Real-time aircraft tracking in C++ using an RTL-SDR dongle. Decodes ADS-B Mode S transmissions at 1090 MHz from scratch — no GNU Radio, no dump1090.

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![CI](https://github.com/GageLawton/lpt/actions/workflows/ci.yml/badge.svg)](https://github.com/GageLawton/lpt/actions/workflows/ci.yml)
[![codecov](https://codecov.io/gh/GageLawton/lpt/branch/main/graph/badge.svg)](https://codecov.io/gh/GageLawton/lpt)

---

## Quick start

On Linux or macOS:

```bash
sudo apt-get install cmake g++ pkg-config librtlsdr-dev libsdl2-dev   # Debian/Ubuntu
git clone https://github.com/GageLawton/lpt.git
cd lpt
cmake -B build
cmake --build build
ctest --test-dir build
./build/lpt-web --replay my-capture.bin      # run from the repo root
```

Then open <http://localhost:8080>. `--replay` needs a raw IQ capture (interleaved unsigned 8-bit I/Q at 2 MS/s, the format `rtl_sdr` writes, e.g. `rtl_sdr -f 1090000000 -s 2000000 -g 40 my-capture.bin`); no capture file is shipped in the repo. With a dongle attached, omit `--replay`.

`lpt-web` serves its UI from the relative `web/` directory, so start it from the repository root.

### Platform support

| Platform | Status |
|---|---|
| Linux | Supported (CI runs on Ubuntu) |
| macOS | Expected to work with Homebrew `librtlsdr`, `sdl2`, `pkg-config`; not covered by CI |
| Windows | Not supported yet: the signal handling uses POSIX `sigaction` and the HTTP server needs `ws2_32`. Use WSL2 or a Linux machine |

---

## Overview

lpt listens on 1090 MHz with a cheap RTL-SDR USB dongle and builds a live map of aircraft overhead. Every stage of the receive chain is implemented from scratch in C++17:

```
RTL-SDR hardware
      │  raw IQ bytes (uint8, 2 MSPS)
      ▼
 IQ → magnitude        (dsp/mag)
      │  float amplitude samples
      ▼
 Preamble detector      (dsp/preamble)
      │  frame start offset
      ▼
 OOK demodulator        (dsp/demod)
      │  bit stream (56 or 112 bits / frame)
      ▼
 Mode S parser + CRC    (decoder/modes, decoder/crc)
      │  ModeSFrame  (ICAO, raw payload)
      ▼
 Payload decoders
  ├─ CPR → lat/lon      (decoder/cpr)
  ├─ Altitude           (decoder/altitude)
  ├─ Velocity           (decoder/velocity)
  ├─ Callsign           (decoder/callsign)
  ├─ Surface position   (decoder/surface; TC 5–8)
  └─ Squawk / emergency (DF5/21 and TC 28, in main-web.cpp)
      │  Aircraft state
      ▼
 Aircraft state table   (tracker/aircraft_table)
      │  live fleet
      ▼
 ├─ SDL2 map renderer     (renderer/map, renderer/aircraft)  → lpt
 └─ HTTP + SSE server     (web/server)                       → lpt-web → browser scope
```

The native `lpt` binary decodes DF17/18 airborne position, velocity and callsign only; `lpt-web` also handles surface position, GNSS altitude, DF5/21 squawk and TC 28 emergency status.

---

## Hardware setup

### RTL-SDR dongle

Any RTL2832U-based USB dongle works. Well-tested options:

- **RTL-SDR Blog V3 / V4** — best sensitivity, 1090 MHz SMA connector
- **Nooelec NESDR Smart** — good budget option
- **Generic DVB-T sticks** — work but are noisier

Pair the dongle with a **1090 MHz bandpass filter + antenna** for best range. A simple quarter-wave monopole (~6.9 cm wire) on a ground plane works, but a dedicated ADS-B antenna significantly improves coverage.

### Linux driver install

```bash
sudo apt-get install librtlsdr-dev rtl-sdr
```

### udev rules (run without sudo)

Create `/etc/udev/rules.d/rtl-sdr.rules`:

```
SUBSYSTEM=="usb", ATTRS{idVendor}=="0bda", ATTRS{idProduct}=="2832", GROUP="plugdev", MODE="0664"
SUBSYSTEM=="usb", ATTRS{idVendor}=="0bda", ATTRS{idProduct}=="2838", GROUP="plugdev", MODE="0664"
```

Then reload and add your user to `plugdev`:

```bash
sudo udevadm control --reload-rules
sudo usermod -aG plugdev $USER
# Log out and back in for the group change to take effect
```

### Blacklist the DVB-T kernel module

The generic DVB-T driver claims the device and prevents rtl-sdr from opening it:

```bash
echo 'blacklist dvb_usb_rtl28xxu' | sudo tee /etc/modprobe.d/blacklist-rtl.conf
sudo modprobe -r dvb_usb_rtl28xxu
```

### Verify the dongle is detected

```bash
rtl_test -t
# Should print: Found 1 device(s): ...
```

---

## Dependencies

- CMake 3.16+ and a C++17 compiler
- `pkg-config` (CMake configuration fails without it)
- `librtlsdr` (needed to build both `lpt` and `lpt-web`, even to run `--replay`)
- SDL2 (only for the native `lpt` map; `lpt-web` does not need it)

On Debian/Ubuntu: `sudo apt-get install cmake g++ pkg-config librtlsdr-dev libsdl2-dev`.


## Web display (lpt-web)

The project also includes a browser-based aircraft scope using `lpt-web`.

### Build

```bash
# Requires: cmake 3.16+, pkg-config, librtlsdr, g++
cmake -B build
cmake --build build --target lpt-web
```

### Run

```bash
./build/lpt-web [OPTIONS]

  --port N       HTTP server port                      (default: 8080)
  --lat DEG      Receiver latitude in decimal degrees  (default: 37.7749)
  --lon DEG      Receiver longitude in decimal degrees (default: -122.4194)
  --label STR    Receiver label shown on scope header  (default: HOME)
  --gain N       RTL-SDR gain in tenths of a dB        (default: auto AGC; 496 = 49.6 dB)
  --timeout MS   Aircraft expiry window in milliseconds (default: 60000)
  --replay FILE  Replay a raw IQ capture file instead of live hardware
  --help         Print this message and exit

# Run from the repository root (the UI is served from ./web)
# Open http://localhost:<port> in your browser
```

### Architecture

`lpt-web` streams decoded aircraft data from the C++ ADS-B processing pipeline to a browser-based CRT scope using Server-Sent Events (SSE). The pipeline includes RTL-SDR signal capture, DSP processing, Mode S decoding, aircraft tracking, and live browser rendering.

### SSE event format

`lpt-web` pushes one JSON object per second to the `/events` endpoint:

```json
{
  "receiver": {
    "lat": 37.7749,
    "lon": -122.4194,
    "label": "HOME"
  },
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
      "posAgeMs": 850,
      "trail": [
        { "lat": 37.6200, "lon": -122.3750 }
      ]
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
|-------|------|-------------|
| `receiver.lat/lon` | float | Configured receiver position (degrees) |
| `stats.msgsLastSec` | int | Mode S frames decoded in the last second |
| `stats.crcFailLastSec` | int | Frames that failed CRC in the last second |
| `stats.uptimeSec` | float | Seconds since `lpt-web` started |
| `stats.bufOverflows` | int | Ring-buffer overflows since startup |
| `stats.bufFillPct` | int | Ring-buffer fill level, 0–100 |
| `planes[].alt` | int | Altitude in feet (Gillham-decoded) |
| `planes[].spd` | float | Speed in knots: ground speed (airspeed for velocity subtype 3/4; MOV for surface targets) |
| `planes[].hdg` | float | Degrees 0–360: ground track (true north), or magnetic heading for velocity subtype 3/4 |
| `planes[].firstSeenMs`, `lastSeenMs` | int | Server monotonic clock in ms since boot (not Unix epoch); only differences are meaningful |
| `planes[].vs` | int | Vertical speed in feet/minute (positive = climbing) |
| `planes[].posAgeMs` | int | Milliseconds since last successful position decode |
| `planes[].trail` | array | Recent position fixes, oldest first |
| `partialPlanes` | array | Aircraft heard via callsign/squawk/emergency only — no position fix yet |
| `planes[].cat` | optional int | Emitter category `(TC << 3) \| CA`, e.g. 163 = TC 4, CA 3 (omitted when zero) |
| `planes[].sqk` | optional string | Mode A squawk, four digits (omitted when zero) |
| `planes[].emrg` | optional int | Emergency state: 1 general, 2 medical, 3 minimum fuel, 4 no radio, 5 unlawful interference, 6 downed aircraft (omitted when zero) |

---

## Native display (lpt)

The SDL2 build renders a live map directly on the desktop. It is built only when both `librtlsdr` and SDL2 are found by `pkg-config`:

```bash
sudo apt-get install libsdl2-dev   # in addition to the dependencies above
cmake -B build
cmake --build build --target lpt
```

```bash
./build/lpt [OPTIONS]

  --lat DEG      Receiver latitude in decimal degrees  (default: 37.7749)
  --lon DEG      Receiver longitude in decimal degrees (default: -122.4194)
  --label STR    Receiver label                        (default: HOME)
  --replay FILE  Replay a raw IQ capture file instead of live hardware
  --help         Print this message and exit
```

## Screenshots

![CRT phosphor scope](docs/screenshot.png)

*Illustrative mock-up with a simulated fleet, not a capture from a live receiver. It will be replaced with a real screenshot once decoding is verified against hardware.*

## License

MIT. The vendored single-header HTTP server [cpp-httplib](https://github.com/yhirose/cpp-httplib) (`vendor/httplib.h`) is Copyright (c) Yuji Hirose and also MIT-licensed.

