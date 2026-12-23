import type { Env } from './env';
import type { Progress } from './progress';

export const OFFLINE_S = 120;

/** Everything the map needs. Reads one row per bus. */
export async function liveBuses(env: Env, now: number, all: boolean) {
  const { results } = await env.DB.prepare(
    `SELECT v.id, v.name, v.public, v.route_id, s.t, s.lat, s.lon, s.spd, s.hdg, s.ign, s.progress
       FROM vehicles v JOIN vehicle_state s ON s.vehicle_id = v.id
      ${all ? '' : 'WHERE v.public = 1'}
      ORDER BY v.name`,
  ).all<Record<'id' | 'public' | 't' | 'lat' | 'lon', number> & Record<'route_id' | 'spd' | 'hdg' | 'ign', number | null> & { name: string; progress: string | null }>();
  return results.map(({ progress: json, ...bus }) => {
    const p = json ? (JSON.parse(json) as Progress) : null;
    const online = now - bus.t <= OFFLINE_S;
    // The manager may have changed the route since the last report.
    const on = online && p && p.route === bus.route_id ? p : null;
    return {
      ...bus,
      public: bus.public === 1,
      status: !online ? 'offline' : bus.ign === 0 ? 'parked' : (bus.spd ?? 0) >= 3 ? 'moving' : 'stopped',
      progress: on && { along: on.along, dir: on.dir, waiting: on.waiting, stop: on.stop, etas: on.etas },
    };
  });
}
