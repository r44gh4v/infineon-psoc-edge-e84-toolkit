"use strict";

// Raw packets stay separate from the sanitized readings used to draw charts.
const readingGroups = {
  motion: {acc: 3, gyr: 3},
  climate: {temp: 0, rh: 0, rh_age_ms: 0},
  pressure: {press_hpa: 0, press_temp: 0, alt_m: 0},
  compass: {mag: 3, heading: 0, mag_temp: 0, tilt_ok: 0, mag_cal: 0},
  audio: {mic_db: 2, mic_peak_db: 2, mic_zc_hz: 0, mic_n: 0},
  radar: {presence: 0, radar_live: 0, range_m: 0, motion: 0, snr: 0, frames: 0},
  gpio: {btn: 0, led: 2, rgb: 3}
};

const finite = value => Number.isFinite(value) ? value : null;
const scalar = value => typeof value === "boolean" ? Number(value) : finite(value);
const has = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
const isObject = value => value !== null && typeof value === "object" && !Array.isArray(value);
const sensorTimestamp = packet => isObject(packet) && Number.isInteger(packet.t) && packet.t >= 0 && packet.t <= 0xffffffff;
const radarPacket = packet => isObject(packet) && Number.isFinite(packet.bin_m) && packet.bin_m > 0
  && Array.isArray(packet.static) && Array.isArray(packet.motion)
  && packet.static.length >= 2 && packet.static.length <= 512 && packet.motion.length === packet.static.length
  && Number.isFinite(packet.bin_m * (packet.static.length - 1))
  && [packet.static, packet.motion].every(layer => layer.every(n => Number.isFinite(n) && n >= 0));

function readingOf(packet, key, index) {
  return scalar(index == null ? packet[key] : packet[key]?.[index]);
}

class DashboardData {
  constructor() { this.reset(); }

  reset() {
    this.latest = {};
    this.raw = null;
    this.samples = [];
    this.radar = [];
    this.updated = {};
    this.rejected = 0;
  }

  sample(packet, received = performance.now()) {
    if (!sensorTimestamp(packet)) { this.rejected++; return null; }
    if (this.raw && packet.t < this.raw.t) {
      this.reset();   // board reset or its 32-bit millisecond counter wrapped
    }
    const data = {t: packet.t};
    for (const [group, fields] of Object.entries(readingGroups)) {
      if (!Object.keys(fields).some(key => has(packet, key))) continue;
      this.updated[group] = received;
      for (const [key, size] of Object.entries(fields)) {
        const value = packet[key];
        data[key] = size === 0 ? scalar(value)
          : Array.isArray(value) && value.length === size && value.every(item => scalar(item) != null)
            ? value.map(scalar) : null;
      }
    }
    if (data.radar_live === 0) {
      data.range_m = data.motion = data.snr = null;
      data.presence = 0;
    }
    this.raw = packet;
    Object.assign(this.latest, data);
    this.samples.push(data);
    if (this.samples.length > 7000) this.samples.splice(0, 500);
    return data;
  }

  profile(packet, received = performance.now()) {
    if (!radarPacket(packet)) { this.rejected++; return null; }
    const last = this.radar.at(-1);
    if (last && (last.bin_m !== packet.bin_m || last.motion.length !== packet.motion.length)) this.radar.length = 0;
    const inc = {...packet, received};
    this.radar.push(inc);
    if (this.radar.length > 120) this.radar.shift();
    return inc;
  }

  latestSamples(seconds) {
    const end = this.samples.at(-1)?.t ?? 0;
    return this.samples.filter(sample => sample.t >= end - seconds * 1000);
  }
}

// Assign each frame to a one-second slot. Leave vacant slots blank; do not stretch
// the most recent frame over gaps, and do not color every frame with its own scale.
function radarWindow(frames, layer, seconds, limit) {
  const latest = frames.at(-1);
  if (!latest) return {distance: [], ages: [], cells: [], reference: 0};
  const bins = Math.min(latest[layer].length, Math.floor(limit / latest.bin_m) + 1);
  const distance = Array.from({length: bins}, (_, i) => (i * latest.bin_m).toFixed(2));
  const ages = Array.from({length: seconds}, (_, i) => i === 0 ? "Latest" : "−" + i + " s");
  const byAge = new Map();
  for (const frame of frames) {
    const age = Math.round((latest.received - frame.received) / 1000);
    if (age >= 0 && age < seconds) byAge.set(age, frame);
  }
  // Bin 0 is DC and the firmware excludes it from detection. Keep it visible in
  // raw plots; exclude it from the history's normalization.
  const max = Math.max(0, ...Array.from(byAge.values(), frame => Math.max(0, ...frame[layer].slice(1, bins))));
  const cells = [];
  for (const [age, frame] of byAge) {
    for (let bin = 1; bin < bins; bin++) {
      const amplitude = frame[layer][bin];
      const db = max > 0 && amplitude > 0 ? Math.max(-48, 20 * Math.log10(amplitude / max)) : -48;
      cells.push([bin, age, db, amplitude]);
    }
  }
  return {distance, ages, cells, reference: max};
}

function loadCapture(text) {
  const data = new DashboardData();
  let received = 0, origin = null, accepted = 0;
  for (const line of text.split(/\r?\n/)) {
    if (!line.trim()) continue;
    let packet;
    try { packet = JSON.parse(line); } catch { data.rejected++; continue; }
    if (!isObject(packet)) { data.rejected++; continue; }
    const host = Date.parse(packet.host_time);
    if (Number.isFinite(host)) {
      origin ??= host;
      received = Math.max(received, host - origin);
    } else if (radarPacket(packet)) received += 1000;
    else if (sensorTimestamp(packet)) received = Math.max(received, packet.t);
    if (has(packet, "bin_m")) {
      if (data.profile(packet, received)) accepted++;
    } else if (data.sample(packet, received)) accepted++;
  }
  return {data, accepted};
}
