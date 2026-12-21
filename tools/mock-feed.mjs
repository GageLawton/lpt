#!/usr/bin/env node
// Mock lpt-web server for UI work without RTL-SDR hardware.
//
//   node tools/mock-feed.mjs [--port 8080] [--web web] [--count 28]
//                            [--lat 37.7749] [--lon -122.4194] [--seed 1]
//
// Serves the web/ directory statically and streams /events as SSE (one JSON
// object per second, same shape as the README "SSE event format"). No npm
// dependencies. Traffic is deterministic for a given --seed.

import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const args = Object.fromEntries(
  process.argv.slice(2).reduce((a, v, i, arr) => {
    if (v.startsWith("--")) a.push([v.slice(2), arr[i + 1] && !arr[i + 1].startsWith("--") ? arr[i + 1] : "true"]);
    return a;
  }, [])
);
const here = path.dirname(fileURLToPath(import.meta.url));
const PORT = +(args.port ?? 8080);
const WEB = path.resolve(args.web ?? path.join(here, "..", "web"));
const COUNT = Math.max(15, Math.min(40, +(args.count ?? 28)));
const RX = { lat: +(args.lat ?? 37.7749), lon: +(args.lon ?? -122.4194), label: "HOME" };
const TRAIL_MAX = 30;
const NM_LAT = 60;
const NM_LON = 60 * Math.cos((RX.lat * Math.PI) / 180);

// mulberry32 PRNG so runs are reproducible
let s = +(args.seed ?? 1) >>> 0;
const rnd = () => {
  s = (s + 0x6d2b79f5) >>> 0;
  let t = s;
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};
const between = (a, b) => a + (b - a) * rnd();
const pick = (arr) => arr[Math.floor(rnd() * arr.length)];

const AIRLINES = ["UAL", "DAL", "AAL", "SWA", "ASA", "JBU", "FDX", "UPS", "DLH", "BAW", "KLM", "ACA", "HAL", "NKS"];
const hex = (n) => n.toString(16).toUpperCase().padStart(6, "0");
const usedIcao = new Set();
const newIcao = () => {
  let h;
  do h = hex(0xa00000 + Math.floor(rnd() * 0x0fffff));
  while (usedIcao.has(h));
  usedIcao.add(h);
  return h;
};

const startMs = Date.now();
const planes = [];
let msgsTotal = 14000;

function spawn(opts = {}) {
  // Place on the edge of a 5–110 nm disc with a heading that passes near the receiver.
  const bearing = between(0, 2 * Math.PI);
  const r = opts.r ?? between(5, 110);
  const x = Math.sin(bearing) * r, y = Math.cos(bearing) * r;
  const inbound = (Math.atan2(-x, -y) * 180) / Math.PI;
  const hdg = (((opts.hdg ?? inbound + between(-60, 60)) % 360) + 360) % 360;
  const phase = opts.phase ?? pick(["climb", "descend", "cruise", "cruise", "descend", "climb"]);
  const alt = phase === "climb" ? between(1500, 24000) : phase === "descend" ? between(2500, 20000) : between(28000, 39000);
  const vs = phase === "climb" ? between(800, 2800) : phase === "descend" ? -between(600, 2400) : between(-100, 100);
  const p = {
    icao: newIcao(),
    cs: opts.cs !== undefined ? opts.cs : pick(AIRLINES) + Math.floor(between(1, 9999)),
    lat: RX.lat + y / NM_LAT,
    lon: RX.lon + x / NM_LON,
    alt, vs: Math.round(vs / 50) * 50,
    spd: phase === "cruise" ? between(430, 510) : between(190, 330),
    hdg, turn: rnd() < 0.2 ? between(-0.6, 0.6) : 0,
    cat: pick([3, 3, 3, 4, 5, 2]),
    sqk: String(Math.floor(between(1000, 7000))).padStart(4, "0"),
    emrg: 0,
    msgsRx: Math.floor(between(3, 40)),
    firstSeenMs: Date.now() - Math.floor(between(5, 300) * 1000),
    // aircraft without a position fix yet: heard only by callsign/squawk
    partial: !!opts.partial,
    promoteIn: opts.partial ? Math.floor(between(15, 90)) : 0,
    trail: [],
    ...opts.extra,
  };
  return p;
}

function seed() {
  const n = COUNT;
  const nPartial = Math.max(3, Math.round(n * 0.15));
  for (let i = 0; i < n - nPartial; i++) planes.push(spawn());
  for (let i = 0; i < nPartial; i++) planes.push(spawn({ partial: true }));
  // Guaranteed edge cases
  const emg = planes.find((p) => !p.partial);
  emg.cs = "N777EM"; emg.sqk = "7700"; emg.emrg = 1; emg.alt = 9400; emg.vs = -1800; emg.spd = 240;
  const nocs = planes.filter((p) => !p.partial)[1];
  nocs.cs = ""; nocs.sqk = "1200"; nocs.cat = 0;
  // one close, low aircraft for selection / overlap testing
  const near = planes.filter((p) => !p.partial)[2];
  near.lat = RX.lat + 0.04; near.lon = RX.lon + 0.03; near.alt = 3200; near.vs = -700;
}

function step(dt) {
  for (const p of planes) {
    p.hdg = (p.hdg + p.turn * dt + 360) % 360;
    const rad = (p.hdg * Math.PI) / 180;
    const nm = (p.spd / 3600) * dt;
    p.lat += (Math.cos(rad) * nm) / NM_LAT;
    p.lon += (Math.sin(rad) * nm) / NM_LON;
    p.alt = Math.max(0, p.alt + (p.vs / 60) * dt);
    if (p.alt > 41000 || p.alt < 600) p.vs = -p.vs;
    p.msgsRx += rnd() < 0.7 ? Math.floor(between(1, 4)) : 0;
    if (p.partial) {
      if (--p.promoteIn <= 0) p.partial = false;
    } else {
      p.trail.push({ lat: +p.lat.toFixed(6), lon: +p.lon.toFixed(6) });
      if (p.trail.length > TRAIL_MAX) p.trail.shift();
    }
  }
  // Recycle aircraft that left the 130 nm disc (keep emergency/no-callsign cases alive)
  for (let i = 0; i < planes.length; i++) {
    const p = planes[i];
    const dx = (p.lon - RX.lon) * NM_LON, dy = (p.lat - RX.lat) * NM_LAT;
    if (Math.hypot(dx, dy) > 130) {
      const keep = p.emrg || p.cs === "";
      const fresh = spawn({ partial: rnd() < 0.15, cs: keep ? p.cs : undefined });
      if (keep) Object.assign(fresh, { sqk: p.sqk, emrg: p.emrg, cat: p.cat, alt: p.alt, vs: p.vs });
      usedIcao.delete(p.icao);
      planes[i] = fresh;
    }
  }
}

function snapshot() {
  const now = Date.now();
  const full = [], partial = [];
  let rate = 0;
  for (const p of planes) {
    rate += Math.floor(between(1, 4));
    if (p.partial) {
      const o = { icao: p.icao, posValid: false, sqk: p.sqk, msgsRx: p.msgsRx, trail: [] };
      if (p.cs) o.cs = p.cs;
      if (p.emrg) o.emrg = p.emrg;
      partial.push({ icao: o.icao, cs: p.cs, ...o });
      continue;
    }
    const o = {
      icao: p.icao, cs: p.cs,
      lat: +p.lat.toFixed(6), lon: +p.lon.toFixed(6), posValid: true,
      alt: Math.round(p.alt), spd: +p.spd.toFixed(1), hdg: +p.hdg.toFixed(1), vs: Math.round(p.vs),
      msgsRx: p.msgsRx, firstSeenMs: p.firstSeenMs, lastSeenMs: now,
      lastSeenAgeMs: Math.floor(between(0, 1000)), posAgeMs: Math.floor(between(100, 2500)),
    };
    if (p.cat) o.cat = p.cat;
    if (p.sqk) o.sqk = p.sqk;
    if (p.emrg) o.emrg = p.emrg;
    o.trail = p.trail.slice();
    full.push(o);
  }
  msgsTotal += rate;
  return {
    receiver: RX,
    stats: {
      msgsTotal, msgsLastSec: rate, crcFailLastSec: Math.floor(rate * between(0.02, 0.12)),
      uptimeSec: +((now - startMs) / 1000).toFixed(1), bufOverflows: 0, bufFillPct: Math.floor(between(2, 14)),
    },
    planes: full,
    partialPlanes: partial,
  };
}

seed();
// Pre-warm trails so the scope looks lived-in on first load.
for (let i = 0; i < TRAIL_MAX; i++) step(5);
setInterval(() => step(1), 1000).unref?.();

const MIME = { ".html": "text/html", ".js": "text/javascript", ".jsx": "text/babel", ".css": "text/css", ".png": "image/png", ".svg": "image/svg+xml", ".json": "application/json" };
const clients = new Set();

const server = http.createServer((req, res) => {
  const url = new URL(req.url, "http://x");
  if (url.pathname === "/events") {
    res.writeHead(200, { "Content-Type": "text/event-stream", "Cache-Control": "no-cache", Connection: "keep-alive" });
    const send = () => res.write(`data: ${JSON.stringify(snapshot())}\n\n`);
    send();
    const t = setInterval(send, 1000);
    clients.add(t);
    req.on("close", () => { clearInterval(t); clients.delete(t); });
    return;
  }
  if (req.method === "POST" && url.pathname.startsWith("/select/")) {
    res.writeHead(200, { "Content-Type": "text/plain" });
    return res.end("ok");
  }
  let rel = decodeURIComponent(url.pathname);
  if (rel === "/") rel = "/index.html";
  const file = path.join(WEB, rel);
  if (!file.startsWith(WEB + path.sep) || !fs.existsSync(file) || !fs.statSync(file).isFile()) {
    res.writeHead(404);
    return res.end("not found");
  }
  res.writeHead(200, { "Content-Type": MIME[path.extname(file)] ?? "application/octet-stream", "Cache-Control": "no-store" });
  fs.createReadStream(file).pipe(res);
});

server.listen(PORT, () => {
  console.log(`mock-feed: serving ${WEB} on http://localhost:${PORT}  (${COUNT} aircraft, SSE at /events)`);
});
