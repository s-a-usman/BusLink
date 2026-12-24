import { type LatLon, type Route, snap, trackOf } from './geo';

/** Where a bus is along its route, carried from one report to the next. */
export interface Progress {
  route: number;
  t: number;
  /** Metres from the start of the route. */
  along: number;
  /** 1 = towards the last stop, -1 = towards the first, 0 = not known yet. */
  dir: 1 | -1 | 0;
  /** Where the bus was when its direction was last judged. */
  anchor: number;
  /** Recent speed along the route in m/s, stops and traffic included. */
  speed: number;
  /** At the end of a two-way route, or the start of a one-way one, not yet moving off. */
  waiting: boolean;
  /** Index of the stop the bus is standing at. */
  stop: number | null;
  /** [stop index, arrival time]. While waiting: [stop index, seconds after leaving]. */
  etas: [number, number][];
}

export interface Reading {
  t: number;
  lat: number;
  lon: number;
  spd: number | null;
}

const START_SPEED = 6.5; // the version 1 firmware's figure, used until a bus has history
const MIN_SPEED = 2.5;
const MAX_SPEED = 22;
const SPEED_MEMORY_S = 300;
const OFF_ROUTE_M = 400; // wide, because a route may be drawn as straight lines between stops
const TURN_M = 150;
const AT_STOP_M = 80;
const FORGET_S = 900;

/** Returns null when the bus is not on the route, so no arrival times are shown. */
export function advance(route: Route, prev: Progress | null, r: Reading): Progress | null {
  const track = trackOf(route);
  if (!track) return null;
  const { length } = track;
  const loop = route.kind === 'loop';
  const before = prev && prev.route === route.id && r.t - prev.t <= FORGET_S && r.t > prev.t ? prev : null;

  const p: LatLon = [r.lat, r.lon];
  const { along, off } = snap(track.points, track.at, p, before?.along);
  if (off > OFF_ROUTE_M) return null;

  let step = before ? along - before.along : 0;
  if (loop && step < -length / 2) step += length;
  if (loop && step > length / 2) step -= length;

  let dir: Progress['dir'] = route.kind === 'two_way' ? (before?.dir ?? 0) : 1;
  let anchor = before?.anchor ?? along;
  if (route.kind === 'two_way' && Math.abs(along - anchor) >= TURN_M) {
    dir = along > anchor ? 1 : -1;
    anchor = along;
  } else if ((dir === 1 && along > anchor) || (dir === -1 && along < anchor)) {
    anchor = along; // follow the bus, so a turn is measured from its furthest point
  }

  const atStart = !loop && along <= AT_STOP_M;
  const atEnd = !loop && along >= length - AT_STOP_M;
  let waiting = false;
  if (route.kind === 'two_way' && (atStart || atEnd)) {
    dir = atStart ? 1 : -1;
    anchor = along;
    waiting = true;
  } else if (route.kind === 'one_way' && atStart) {
    waiting = true;
  }

  let speed = before?.speed ?? START_SPEED;
  if (before && !waiting && !before.waiting) {
    const dt = r.t - before.t;
    const weight = 1 - Math.exp(-dt / SPEED_MEMORY_S);
    speed += (Math.min(MAX_SPEED, Math.abs(step) / dt) - speed) * weight;
  }

  let stop: number | null = null;
  if ((r.spd ?? 0) < 8) {
    let nearest = AT_STOP_M;
    track.stops.forEach((s, i) => {
      const gap = Math.abs(s - along);
      if (gap <= nearest) {
        nearest = gap;
        stop = i;
      }
    });
  }

  const etas: [number, number][] = [];
  if (dir !== 0) {
    const pace = Math.max(MIN_SPEED, speed);
    track.stops.forEach((s, i) => {
      if (i === stop) return;
      let ahead = (s - along) * dir;
      if (loop && ahead < 0) ahead += length;
      if (ahead <= 0) return;
      const seconds = Math.round(ahead / pace);
      etas.push([i, waiting ? seconds : r.t + seconds]);
    });
    etas.sort((a, b) => a[1] - b[1]);
  }

  return { route: route.id, t: r.t, along: Math.round(along), dir, anchor: Math.round(anchor), speed: Math.round(speed * 100) / 100, waiting, stop, etas };
}
