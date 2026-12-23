import type { Env } from './env';
import { type Progress, advance } from './progress';
import { type RouteRow, parseRoute } from './routes';

/** What the EMQX rule forwards for each message. */
export interface Forwarded {
  username?: unknown;
  topic?: unknown;
  payload?: unknown;
}

interface Reading {
  t: number;
  lat: number;
  lon: number;
  spd: number | null;
  hdg: number | null;
  sat: number | null;
  sig: number | null;
  ign: number | null;
  bat: number | null;
}

const MAX_AGE_S = 7 * 86400;
const MAX_AHEAD_S = 300;
const MAX_READINGS = 100;

const num = (v: unknown, min: number, max: number): number | null =>
  typeof v === 'number' && Number.isFinite(v) && v >= min && v <= max ? v : null;
const flag = (v: unknown): number | null => (v === 1 || v === true ? 1 : v === 0 || v === false ? 0 : null);
const whole = (v: number | null) => (v === null ? null : Math.round(v));

function parseReading(raw: unknown, now: number): Reading | null {
  if (!raw || typeof raw !== 'object') return null;
  const r = raw as Record<string, unknown>;
  const t = num(r.t, now - MAX_AGE_S, now + MAX_AHEAD_S);
  const lat = num(r.la, -90, 90);
  const lon = num(r.lo, -180, 180);
  if (t === null || lat === null || lon === null || (lat === 0 && lon === 0)) return null;
  const sig = num(r.sig, 0, 31);
  return {
    t: Math.floor(t),
    lat,
    lon,
    spd: num(r.sp, 0, 250),
    hdg: num(r.hd, 0, 360),
    sat: whole(num(r.sat, 0, 200)),
    sig: whole(sig),
    ign: flag(r.ig),
    bat: flag(r.bat),
  };
}

export type IngestResult = { ok: true; stored: number; dropped: number } | { ok: false; reason: string };

/**
 * Handles one forwarded message. A refusal is final: the caller answers 200 so
 * that the broker does not keep retrying it. Database errors are thrown, and
 * those the broker should retry.
 */
export async function ingest(env: Env, msg: Forwarded, now: number): Promise<IngestResult> {
  const match = typeof msg.topic === 'string' && /^buslink\/v1\/([A-Z0-9-]{3,20})\/(report|status)$/.exec(msg.topic);
  if (!match) return { ok: false, reason: 'unknown topic' };
  const [, deviceId, kind] = match;
  // The broker checked this username's password, so it says who really sent the message.
  if (msg.username !== deviceId) return { ok: false, reason: 'topic does not belong to sender' };

  let body: Record<string, unknown>;
  try {
    const parsed = typeof msg.payload === 'string' ? JSON.parse(msg.payload) : msg.payload;
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) throw new Error();
    body = parsed as Record<string, unknown>;
  } catch {
    return { ok: false, reason: 'payload is not JSON' };
  }
  if (body.v !== 1) return { ok: false, reason: 'unknown version' };

  const device = await env.DB.prepare(
    `SELECT d.blocked, d.registered_at, d.vehicle_id, v.route_id, s.t, s.progress
       FROM devices d
       LEFT JOIN vehicles v ON v.id = d.vehicle_id
       LEFT JOIN vehicle_state s ON s.vehicle_id = d.vehicle_id
      WHERE d.id = ?`,
  )
    .bind(deviceId)
    .first<{
      blocked: number;
      registered_at: number | null;
      vehicle_id: number | null;
      route_id: number | null;
      t: number | null;
      progress: string | null;
    }>();
  if (!device || device.blocked || !device.registered_at) return { ok: false, reason: 'unknown or blocked device' };

  if (kind === 'status') {
    const fw = typeof body.fw === 'string' ? body.fw.slice(0, 32) : null;
    await env.DB.prepare('UPDATE devices SET online = ?, fw = COALESCE(?, fw), seen_at = ? WHERE id = ?')
      .bind(flag(body.on), fw, now, deviceId)
      .run();
    return { ok: true, stored: 0, dropped: 0 };
  }

  const raw = Array.isArray(body.r) ? body.r.slice(0, MAX_READINGS) : [];
  const readings = raw.map((r) => parseReading(r, now)).filter((r) => r !== null);
  readings.sort((a, b) => a.t - b.t);
  const dropped = raw.length - readings.length;
  if (readings.length === 0) return { ok: true, stored: 0, dropped };

  if (device.vehicle_id === null) {
    // Not on a vehicle yet, as on the bench: note that it is alive and keep nothing else.
    await env.DB.prepare('UPDATE devices SET seen_at = ? WHERE id = ?').bind(now, deviceId).run();
    return { ok: true, stored: 0, dropped };
  }

  const statements = [
    env.DB.prepare(
      `INSERT OR IGNORE INTO positions (vehicle_id, t, lat, lon, spd, hdg, sat, sig, ign, bat)
       SELECT ?1, value->>'t', value->>'lat', value->>'lon', value->>'spd', value->>'hdg',
              value->>'sat', value->>'sig', value->>'ign', value->>'bat'
         FROM json_each(?2)`,
    ).bind(device.vehicle_id, JSON.stringify(readings)),
  ];

  // Saved readings can arrive after live ones. They fill in history without moving the bus back.
  const fresh = readings.filter((r) => device.t === null || r.t > device.t);
  if (fresh.length > 0) {
    let progress: Progress | null = null;
    if (device.route_id !== null) {
      const row = await env.DB.prepare('SELECT * FROM routes WHERE id = ?').bind(device.route_id).first<RouteRow>();
      if (row) {
        const route = parseRoute(row);
        progress = device.progress ? (JSON.parse(device.progress) as Progress) : null;
        for (const r of fresh) progress = advance(route, progress, r);
      }
    }
    const s = fresh[fresh.length - 1];
    statements.push(
      env.DB.prepare(
        `INSERT INTO vehicle_state (vehicle_id, t, lat, lon, spd, hdg, sat, sig, ign, bat, progress)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
         ON CONFLICT (vehicle_id) DO UPDATE SET
           t = excluded.t, lat = excluded.lat, lon = excluded.lon, spd = excluded.spd, hdg = excluded.hdg,
           sat = excluded.sat, sig = excluded.sig, ign = excluded.ign, bat = excluded.bat, progress = excluded.progress
         WHERE excluded.t > vehicle_state.t`,
      ).bind(device.vehicle_id, s.t, s.lat, s.lon, s.spd, s.hdg, s.sat, s.sig, s.ign, s.bat, progress && JSON.stringify(progress)),
    );
  }

  const [inserted] = await env.DB.batch(statements);
  return { ok: true, stored: inserted.meta.changes, dropped };
}
