// Moves a pretend bus along a line and says what a tracker on it would report.

const M_PER_DEG = 111_320;

export const BUK_ROUTE = [
  { name: 'Old Site', lat: 11.9808, lon: 8.48299 },
  { name: 'Kabuga', lat: 11.98621, lon: 8.47953 },
  { name: 'Janbulo', lat: 11.98055, lon: 8.46682 },
  { name: 'Rijiyar Zaki', lat: 11.97499, lon: 8.45259 },
  { name: 'Rimin Gata', lat: 11.96955, lon: 8.44084 },
  { name: 'New Site Gate', lat: 11.96475, lon: 8.43089 },
  { name: 'Faculty of Education', lat: 11.97194, lon: 8.4302 },
  { name: 'New Site', lat: 11.97254, lon: 8.42647 },
];

/** A repeatable random number source, so a run can be replayed exactly. */
export function random(seed) {
  return () => {
    seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 2 ** 32;
  };
}

export class Bus {
  /** `start` is how far along the line to begin, 0 to 1. */
  constructor({ stops, seed = 1, start = 0, cruise = 9, dwell = 25, layover = 240, engineOff = true }) {
    this.stops = stops;
    this.rand = random(seed);
    this.cruise = cruise;
    this.dwell = dwell;
    this.layover = layover;
    this.engineOff = engineOff;
    this.at = [0];
    for (let i = 1; i < stops.length; i++) this.at.push(this.at[i - 1] + gap(stops[i - 1], stops[i]));
    this.length = this.at.at(-1);
    this.along = start * this.length;
    this.dir = 1;
    this.speed = 0;
    this.wait = 0;
    this.ended = false;
  }

  /** Moves on by one second. */
  tick() {
    if (this.wait > 0) {
      this.wait--;
      this.speed = 0;
      return;
    }
    this.ended = false;
    const next = this.dir === 1 ? this.at.find((a) => a > this.along + 0.5) : this.at.findLast((a) => a < this.along - 0.5);
    const left = Math.abs(next - this.along);
    if (this.rand() < 0.002) this.jam = 20 + this.rand() * 60; // traffic
    if (this.jam > 0) this.jam--;
    const want = Math.min(this.jam > 0 ? 1.5 : this.cruise * (0.85 + this.rand() * 0.3), Math.sqrt(2 * left) + 0.5);
    this.speed += Math.max(-2, Math.min(1, want - this.speed));
    const step = Math.min(left, this.speed);
    this.along += step * this.dir;
    if (left - step < 1) {
      this.along = next;
      this.ended = next === 0 || next === this.length;
      this.wait = Math.round((this.ended ? this.layover : this.dwell) * (0.6 + this.rand() * 0.8));
      if (this.ended) this.dir = -this.dir;
      this.speed = 0;
    }
  }

  get moving() {
    return this.speed > 0.5;
  }

  /** One reading in the tracker's message format. */
  reading(t) {
    let i = this.at.findIndex((a) => a > this.along) - 1;
    if (i < 0) i = this.at.length - 2;
    const f = (this.along - this.at[i]) / (this.at[i + 1] - this.at[i]);
    const [a, b] = [this.stops[i], this.stops[i + 1]];
    const lat = a.lat + (b.lat - a.lat) * f;
    const lon = a.lon + (b.lon - a.lon) * f;
    const east = (b.lon - a.lon) * Math.cos((lat * Math.PI) / 180) * this.dir;
    const north = (b.lat - a.lat) * this.dir;
    const jitter = () => ((this.rand() + this.rand() - 1) * 6) / M_PER_DEG;
    return {
      t,
      la: round(lat + jitter(), 5),
      lo: round(lon + jitter(), 5),
      sp: round(this.speed * 3.6, 1),
      hd: Math.round((Math.atan2(east, north) * 180) / Math.PI + 360) % 360,
      sat: 7 + Math.floor(this.rand() * 6),
      sig: 12 + Math.floor(this.rand() * 14),
      ig: this.engineOff && this.ended && this.wait > 0 ? 0 : 1,
      bat: 0,
    };
  }
}

const round = (v, places) => Number(v.toFixed(places));

function gap(a, b) {
  const y = (b.lat - a.lat) * M_PER_DEG;
  const x = (b.lon - a.lon) * M_PER_DEG * Math.cos((a.lat * Math.PI) / 180);
  return Math.hypot(x, y);
}
