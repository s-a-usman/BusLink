import { type LatLon, type Stop, distance } from './geo';

/** [t, lat, lon, spd, ign], oldest first. */
export type HistoryRow = [number, number, number, number | null, number | null];

export interface Trip {
  start: number;
  end: number;
  km: number;
  max_kmh: number;
  from: string | null;
  to: string | null;
  /** [t, lat, lon] */
  points: [number, number, number][];
}

const MOVING_KMH = 5;
const STOPPED_S = 300; // long enough to sit out a traffic jam or a bus stop
const GAP_S = 900;
const MIN_TRIP_M = 300;
const MAX_POINTS = 400;
const NEAR_STOP_M = 250;

function nearestStop(p: LatLon, stops: Stop[]): string | null {
  let name: string | null = null;
  let best = NEAR_STOP_M;
  for (const s of stops) {
    const d = distance(p, [s.lat, s.lon]);
    if (d < best) {
      best = d;
      name = s.name;
    }
  }
  return name;
}

/** Splits one vehicle's readings into trips at long stops, engine-off and gaps. */
export function splitTrips(rows: HistoryRow[], stops: Stop[]): Trip[] {
  const trips: Trip[] = [];
  let first = -1;
  let last = -1;

  const close = () => {
    if (first < 0) return;
    const part = rows.slice(Math.max(0, first), last + 1);
    first = -1;
    let metres = 0;
    let max = 0;
    for (let i = 0; i < part.length; i++) {
      if (i > 0) metres += distance([part[i - 1][1], part[i - 1][2]], [part[i][1], part[i][2]]);
      max = Math.max(max, part[i][3] ?? 0);
    }
    if (metres < MIN_TRIP_M) return;
    const every = Math.ceil(part.length / MAX_POINTS);
    const a = part[0];
    const b = part[part.length - 1];
    trips.push({
      start: a[0],
      end: b[0],
      km: Math.round(metres / 100) / 10,
      max_kmh: Math.round(max),
      from: nearestStop([a[1], a[2]], stops),
      to: nearestStop([b[1], b[2]], stops),
      points: part.filter((_, i) => i % every === 0 || i === part.length - 1).map((r) => [r[0], r[1], r[2]]),
    });
  };

  for (let i = 0; i < rows.length; i++) {
    const [t, , , spd, ign] = rows[i];
    if (first >= 0) {
      const gap = t - rows[i - 1][0] > GAP_S;
      if (gap || t - rows[last][0] > STOPPED_S || (ign === 0 && (spd ?? 0) < MOVING_KMH)) close();
    }
    if ((spd ?? 0) >= MOVING_KMH) {
      // Begin at the standing reading just before the bus moved off, if there is one.
      if (first < 0) first = i > 0 && t - rows[i - 1][0] <= 90 ? i - 1 : i;
      last = i;
    } else if (first >= 0 && last === i - 1 && (rows[last][3] ?? 0) >= MOVING_KMH) {
      last = i; // the first standing reading is where the bus stopped
    }
  }
  close();
  return trips;
}
