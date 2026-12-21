# Internet feed (`--source net`)

`lpt-web` can show aircraft from a public ADS-B API instead of a radio. No dongle or antenna is needed. This mode is `lpt-web` only.

```bash
./build/lpt-web --source net --lat 47.45 --lon -122.30
```

`--lat` and `--lon` are required: they are the centre of the query, and they are **sent to the provider** with every request.

## Options

| Option | Default | Description |
|---|---|---|
| `--net-url URL` | `https://api.adsb.lol/v2/point/{lat}/{lon}/{radius}` | Any readsb-format endpoint; `{lat}`, `{lon}` and `{radius}` are substituted. Redirects are not followed, so give the final URL; a 3xx counts as a failed poll |
| `--net-radius NM` | 50 | Query radius in nautical miles, 1–250 |
| `--net-interval S` | 10 | Seconds between polls, minimum 1 |
| `--net-key KEY` | — | Sent as `x-api-key`. Prefer the `LPT_NET_KEY` environment variable, which keeps the key out of the process list and shell history |
| `--timeout MS` | 60000 | Aircraft expiry window |

HTTPS needs OpenSSL 3 development files at build time (`libssl-dev` on Debian/Ubuntu; CMake option `LPT_WITH_OPENSSL`, auto-detected). Without it only `http://` URLs work, and the default adsb.lol URL does not.

## Default provider: adsb.lol

[adsb.lol](https://www.adsb.lol) is the default. The figures below come from its [API page](https://www.adsb.lol/docs/open-data/api/) and [privacy and licence page](https://www.adsb.lol/docs/privacy-license), as read on 2026-12-20. Check them for current terms.

**Licence and attribution.** API data is published under the [Open Database License (ODbL) 1.0](https://opendatacommons.org/licenses/odbl/1-0/). adsb.lol does not prescribe an attribution wording on those pages; if you publish or share data or screenshots from this mode, credit it, for example "Contains data from adsb.lol, available under the ODbL 1.0", and read the ODbL's share-alike terms before redistributing a database. The data is provided "as is", with no accuracy or availability guarantee. Do not use it for navigation or safety decisions.

**Rate limits.**

| Tier | Requests per day |
|---|---|
| No key | 500 per IP |
| Free key by request form | 1,000 |
| Free key for feeders (you feed the network) | 7,200 |

Over quota the API returns HTTP `429` with `Retry-After`; lpt waits and retries, honouring `Retry-After` up to 24 hours. At startup it warns if keyless adsb.lol is polled more often than every 173 s. The browser scope does not yet show when the feed is down; check the terminal log.

> **Without a key, the default 10 s interval uses the daily 500 requests in about 80 minutes.** To run all day without a key, use `--net-interval 180` or more (86,400 s ÷ 500 ≈ 173 s). Note that aircraft expire after `--timeout` (60 s by default), so raise it too, for example `--timeout 400000`.

The limits can change. adsb.lol has also said that an API key, obtained by feeding the network, may be required in future.
