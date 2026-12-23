export type LatLon = [lat: number, lon: number];

export interface Stop {
  name: string;
  lat: number;
  lon: number;
}

export interface Route {
  id: number;
  name: string;
  kind: 'two_way' | 'one_way' | 'loop';
  stops: Stop[];
  path: LatLon[];
}

const M_PER_DEG = 111_320;

/** Metres between two points. Flat-earth maths is well within GPS error at city scale. */
export function distance(a: LatLon, b: LatLon): number {
  const y = (b[0] - a[0]) * M_PER_DEG;
  const x = (b[1] - a[1]) * M_PER_DEG * Math.cos((a[0] * Math.PI) / 180);
  return Math.hypot(x, y);
}

export interface Track {
  points: LatLon[];
  /** Metres from the start to each point. */
  at: number[];
  length: number;
  /** Metres from the start to each stop. */
  stops: number[];
}

export interface Snap {
  along: number;
  off: number;
}

/**
 * The nearest place on the track. Where a track passes close to itself, `near`
 * settles which pass the bus is on by preferring the one closest to its last place.
 */
export function snap(points: LatLon[], at: number[], p: LatLon, near?: number, from = 0): Snap {
  let best: Snap = { along: 0, off: Infinity };
  let bestScore = Infinity;
  const cos = Math.cos((p[0] * Math.PI) / 180);
  for (let i = 0; i < points.length - 1; i++) {
    if (at[i + 1] < from) continue;
    const ax = (points[i][1] - p[1]) * M_PER_DEG * cos;
    const ay = (points[i][0] - p[0]) * M_PER_DEG;
    const dx = (points[i + 1][1] - points[i][1]) * M_PER_DEG * cos;
    const dy = (points[i + 1][0] - points[i][0]) * M_PER_DEG;
    const len2 = dx * dx + dy * dy;
    const f = len2 === 0 ? 0 : Math.min(1, Math.max(0, -(ax * dx + ay * dy) / len2));
    const off = Math.hypot(ax + f * dx, ay + f * dy);
    const along = at[i] + f * (at[i + 1] - at[i]);
    if (along < from) continue;
    const score = off + (near === undefined ? 0 : Math.min(200, Math.abs(along - near) * 0.1));
    if (score < bestScore) {
      bestScore = score;
      best = { along, off };
    }
  }
  return best;
}

const tracks = new WeakMap<Route, Track | null>();

/** Worked out once per route object, since a saved batch needs it for every reading. */
export function trackOf(route: Route): Track | null {
  let track = tracks.get(route);
  if (track === undefined) tracks.set(route, (track = buildTrack(route)));
  return track;
}

function buildTrack(route: Route): Track | null {
  if (route.stops.length < 2) return null;
  const points: LatLon[] =
    route.path.length >= 2 ? [...route.path] : route.stops.map((s): LatLon => [s.lat, s.lon]);
  if (route.kind === 'loop' && distance(points[0], points[points.length - 1]) > 1) points.push(points[0]);
  const at = [0];
  for (let i = 1; i < points.length; i++) at.push(at[i - 1] + distance(points[i - 1], points[i]));
  const length = at[at.length - 1];
  if (length < 1) return null;
  // Stops are in travel order, so each one is looked for after the one before it.
  const stops: number[] = [];
  let from = 0;
  for (const s of route.stops) {
    const found = snap(points, at, [s.lat, s.lon], undefined, from);
    const along = found.off === Infinity ? from : found.along;
    stops.push(along);
    from = along;
  }
  return { points, at, length, stops };
}
