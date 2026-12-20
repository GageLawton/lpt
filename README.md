# lpt — ADS-B Plane Tracker

Real-time aircraft tracking in C++ with selectable data sources. The project is designed to support both decoded aircraft data pulled from an internet service and live ADS-B reception with an RTL-SDR dongle. It also supports replaying a recorded radio capture for development and testing. The radio path is written from scratch: no GNU Radio, no dump1090.

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE) [![CI](https://github.com/GageLawton/lpt/actions/workflows/ci.yml/badge.svg)](https://github.com/GageLawton/lpt/actions/workflows/ci.yml) [![codecov](https://codecov.io/gh/GageLawton/lpt/branch/main/graph/badge.svg)](https://codecov.io/gh/GageLawton/lpt)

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
                         ┌─ Internet ADS-B service (planned)
                         │    decoded aircraft reports
                         │    provider adapter
Choose one live source ─┤
                         │    RTL-SDR dongle
                         │    raw IQ samples
                         │    IQ → magnitude → preamble detection
                         │    → OOK demodulation → Mode S + CRC
                         │    → CPR / altitude / velocity / callsign decoders
                         │
                         └─ IQ capture replay (development/testing)
                                  │
                                  ▼
                   Normalized aircraft state
                                  │
                   Aircraft state table / live fleet
                         ┌────────┴────────┐
                         ▼                 ▼
                 SDL2 desktop map    lpt-web CRT scope
                                     HTTP + SSE stream
```

The initial source-selection design is **one source at a time**, chosen with a planned `--source rtlsdr|replay|net` flag (today `--replay FILE` is the only selector). Both live sources should expose the same normalized aircraft fields to the tracker and displays. A provider adapter will translate the chosen service's response into that shared state. This keeps the UI independent of the source and leaves room for a later combined-source mode if needed.

## Data-source plan

| Source | What it supplies | Requirements | Status |
| --- | --- | --- | --- |
| Internet ADS-B service | Already-decoded aircraft reports | Internet connection; a compatible service and its access terms | Planned |
| RTL-SDR | Raw 1090 MHz radio samples, decoded by lpt | RTL2832U-compatible USB dongle and antenna | Implemented, not yet hardware-verified |
| IQ replay | Recorded raw radio samples, decoded by lpt | Capture file | Implemented, not yet verified against known-good captures |

For internet mode, the source adapter will be responsible for fetching and parsing the provider's data, handling unavailable/stale responses, and mapping fields such as aircraft identifier, position, altitude, speed, heading, vertical speed, and last-update time into the common aircraft state. The specific provider, credentials (if any), refresh interval, and geographic query options remain to be chosen. Internet-feed use is subject to provider availability, rate limits, and terms.

## Hardware setup (RTL-SDR mode only)

No SDR hardware is needed at runtime for internet-feed mode or IQ replay. At build time, however, `lpt-web` currently still requires `librtlsdr` and `pkg-config`, because CMake requires them unconditionally; making `librtlsdr` optional is planned work. For live local reception, any RTL2832U-based USB dongle should work. Well-tested options:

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

- CMake 3.16+
- C++17 compiler
- `pkg-config` (required to configure the project)
- `librtlsdr` for live RTL-SDR reception (currently also required to build `lpt-web`, even for replay or future internet mode)
- SDL2 for the native desktop display

## Web display (lpt-web)

The project includes a browser-based aircraft scope served locally by `lpt-web`. It streams the current aircraft state to the browser using Server-Sent Events (SSE). Once the internet adapter is implemented, this same display is intended to work with either live source.

### Build

```sh
cmake -B build
cmake --build build --target lpt-web
```

### Run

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
| `planes[].spd` | float | Ground speed in knots |
| `planes[].hdg` | float | Heading in degrees (0–360, true north) |
| `planes[].vs` | int | Vertical speed in feet/minute (positive = climbing) |
| `planes[].firstSeenMs`, `lastSeenMs` | int | Monotonic milliseconds since boot (steady clock), not Unix epoch time |
| `planes[].posAgeMs` | int | Milliseconds since last successful position decode |
| `planes[].trail` | array | Recent position fixes, oldest first |
| `partialPlanes` | array | Aircraft heard via callsign/squawk/emergency only — no position fix yet |
| `planes[].cat`, `sqk`, `emrg` | optional | Emitter category, Mode A squawk, emergency state (omitted when zero) |

## Native display (lpt)

The SDL2 build renders a live map directly on the desktop. The design goal is for it to consume the same normalized aircraft state as `lpt-web`.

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

![CRT phosphor scope](docs/screenshot.png)

## License

MIT
