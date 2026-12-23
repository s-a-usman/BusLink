import { Hono } from 'hono';
import { cleanEmail, isOwner } from './auth';
import { randomHex, setupCode, sha256 } from './crypto';
import { DEVICE_ID } from './device';
import { type DeviceConfigRow, pushConfig } from './emqx';
import { type App, type Env, jsonBody, nowSeconds } from './env';
import type { LatLon, Stop } from './geo';
import { type HistoryRow, splitTrips } from './trips';

const SETUP_S = 86400;
const LAGOS_S = 3600; // UTC+1 all year

class Invalid extends Error {}

const text = (v: unknown, what: string, max = 60): string => {
  const s = typeof v === 'string' ? v.trim() : '';
  if (!s || s.length > max) throw new Invalid(`Enter ${what} of up to ${max} characters.`);
  return s;
};
const int = (v: unknown, what: string, min: number, max: number): number => {
  if (typeof v !== 'number' || !Number.isInteger(v) || v < min || v > max) {
    throw new Invalid(`${what} must be a whole number from ${min} to ${max}.`);
  }
  return v;
};
const optionalId = (v: unknown): number | null => (v === null || v === undefined || v === '' ? null : int(v, 'ID', 1, 2 ** 31));
const isPoint = (lat: unknown, lon: unknown): lat is number =>
  typeof lat === 'number' && typeof lon === 'number' && Math.abs(lat) <= 90 && Math.abs(lon) <= 180;

function routeFrom(body: Record<string, unknown>) {
  const name = text(body.name, 'a route name');
  if (!['two_way', 'one_way', 'loop'].includes(body.kind as string)) throw new Invalid('Choose how buses run this route.');
  if (!Array.isArray(body.stops) || body.stops.length < 2 || body.stops.length > 60) throw new Invalid('A route needs 2 to 60 stops.');
  const stops: Stop[] = body.stops.map((s) => {
    if (!s || !isPoint(s.lat, s.lon)) throw new Invalid('A stop has no place on the map.');
    return { name: text(s.name, 'a name for every stop'), lat: s.lat, lon: s.lon };
  });
  const raw = Array.isArray(body.path) ? body.path : [];
  if (raw.length > 1000) throw new Invalid('The drawn line has too many points.');
  const path: LatLon[] = raw.map((p) => {
    if (!Array.isArray(p) || !isPoint(p[0], p[1])) throw new Invalid('The drawn line has a bad point.');
    return [p[0], p[1]];
  });
  return [name, body.kind as string, JSON.stringify(stops), JSON.stringify(path)] as const;
}

export const manage = new Hono<App>();

manage.onError((err, c) => {
  if (err instanceof Invalid) return c.json({ error: err.message }, 400);
  if (/UNIQUE constraint failed: devices\.vehicle_id/.test(err.message)) {
    return c.json({ error: 'That bus already has a tracker.' }, 409);
  }
  if (/FOREIGN KEY constraint failed/.test(err.message)) return c.json({ error: 'That bus or route no longer exists.' }, 409);
  console.error(err);
  return c.json({ error: 'Something went wrong. Try again.' }, 500);
});

// Buses

manage.get('/vehicles', async (c) => {
  const { results } = await c.env.DB.prepare(
    `SELECT v.*, d.id AS device_id, s.t FROM vehicles v
       LEFT JOIN devices d ON d.vehicle_id = v.id
       LEFT JOIN vehicle_state s ON s.vehicle_id = v.id ORDER BY v.name`,
  ).all();
  return c.json(results);
});

const vehicleFrom = (b: Record<string, unknown>) =>
  [
    text(b.name, 'a bus name', 40),
    typeof b.plate === 'string' ? b.plate.trim().slice(0, 20) : '',
    b.public ? 1 : 0,
    optionalId(b.route_id),
  ] as const;

manage.post('/vehicles', async (c) => {
  const row = await c.env.DB.prepare('INSERT INTO vehicles (name, plate, public, route_id) VALUES (?, ?, ?, ?) RETURNING id')
    .bind(...vehicleFrom(await jsonBody(c)))
    .first();
  return c.json(row, 201);
});

manage.put('/vehicles/:id', async (c) => {
  const res = await c.env.DB.prepare('UPDATE vehicles SET name = ?, plate = ?, public = ?, route_id = ? WHERE id = ?')
    .bind(...vehicleFrom(await jsonBody(c)), c.req.param('id'))
    .run();
  return res.meta.changes ? c.json({ ok: true }) : c.json({ error: 'That bus no longer exists.' }, 404);
});

// Routes

manage.post('/routes', async (c) => {
  const row = await c.env.DB.prepare('INSERT INTO routes (name, kind, stops, path) VALUES (?, ?, ?, ?) RETURNING id')
    .bind(...routeFrom(await jsonBody(c)))
    .first();
  return c.json(row, 201);
});

manage.put('/routes/:id', async (c) => {
  const res = await c.env.DB.prepare('UPDATE routes SET name = ?, kind = ?, stops = ?, path = ? WHERE id = ?')
    .bind(...routeFrom(await jsonBody(c)), c.req.param('id'))
    .run();
  if (!res.meta.changes) return c.json({ error: 'That route no longer exists.' }, 404);
  // Stop numbers may have moved, so old estimates would name the wrong stops.
  await c.env.DB.prepare('UPDATE vehicle_state SET progress = NULL WHERE vehicle_id IN (SELECT id FROM vehicles WHERE route_id = ?)')
    .bind(c.req.param('id'))
    .run();
  return c.json({ ok: true });
});

manage.delete('/routes/:id', async (c) => {
  await c.env.DB.prepare('DELETE FROM routes WHERE id = ?').bind(c.req.param('id')).run();
  return c.json({ ok: true });
});

// Trackers

manage.get('/devices', async (c) => {
  const now = nowSeconds();
  // Once a setup code has run out, its broker password has no reason to stay here.
  await c.env.DB.prepare('UPDATE devices SET mqtt_password = NULL WHERE mqtt_password IS NOT NULL AND setup_expires <= ?').bind(now).run();
  const { results } = await c.env.DB.prepare(
    `SELECT d.id, d.vehicle_id, v.name AS vehicle, d.registered_at, d.setup_expires, d.blocked, d.online, d.fw,
            max(coalesce(d.seen_at, 0), coalesce(s.t, 0)) AS seen_at, d.move_s, d.park_s, d.batch, d.fw_update,
            s.sat, s.sig, s.bat
       FROM devices d
       LEFT JOIN vehicles v ON v.id = d.vehicle_id
       LEFT JOIN vehicle_state s ON s.vehicle_id = d.vehicle_id ORDER BY d.id`,
  ).all<{ fw_update: string | null }>();
  return c.json(results.map((d) => ({ ...d, fw_update: d.fw_update && JSON.parse(d.fw_update) })));
});

async function openSetup(id: string) {
  const code = setupCode();
  const password = randomHex(16);
  return { code, password, hash: await sha256(`${id}:${code}`), expires: nowSeconds() + SETUP_S };
}

manage.post('/devices', async (c) => {
  const b = await jsonBody(c);
  const id = typeof b.id === 'string' ? b.id.trim().toUpperCase() : '';
  if (!DEVICE_ID.test(id)) throw new Invalid('A tracker ID is 3 to 20 letters, digits or hyphens, such as BL-001.');
  const s = await openSetup(id);
  const res = await c.env.DB.prepare(
    `INSERT INTO devices (id, vehicle_id, setup_hash, setup_expires, mqtt_password) VALUES (?, ?, ?, ?, ?)
     ON CONFLICT (id) DO NOTHING`,
  )
    .bind(id, optionalId(b.vehicle_id), s.hash, s.expires, s.password)
    .run();
  if (!res.meta.changes) return c.json({ error: 'A tracker with that ID already exists.' }, 409);
  return c.json({ id, code: s.code, username: id, password: s.password, expires: s.expires }, 201);
});

/** A fresh code, for a replaced or reset unit. The old unit stops working at once. */
manage.post('/devices/:id/setup', async (c) => {
  const id = c.req.param('id');
  const s = await openSetup(id);
  const res = await c.env.DB.prepare(
    `UPDATE devices SET setup_hash = ?, setup_expires = ?, mqtt_password = ?, key_hash = NULL, registered_at = NULL, blocked = 0 WHERE id = ?`,
  )
    .bind(s.hash, s.expires, s.password, id)
    .run();
  if (!res.meta.changes) return c.json({ error: 'That tracker no longer exists.' }, 404);
  return c.json({ id, code: s.code, username: id, password: s.password, expires: s.expires });
});

manage.post('/devices/:id/block', async (c) => {
  await c.env.DB.prepare('UPDATE devices SET blocked = ? WHERE id = ?')
    .bind((await jsonBody(c)).blocked ? 1 : 0, c.req.param('id'))
    .run();
  return c.json({ ok: true });
});

function firmwareFrom(v: unknown): string | null {
  if (v === null || v === undefined) return null;
  const f = v as Record<string, unknown>;
  const url = text(f.url, 'a download address', 300);
  if (!/^https:\/\//.test(url)) throw new Invalid('The download address must start with https://.');
  const sha = text(f.sha256, 'a SHA-256', 64).toLowerCase();
  if (!/^[0-9a-f]{64}$/.test(sha)) throw new Invalid('The SHA-256 must be 64 hex digits.');
  return JSON.stringify({
    ver: text(f.ver, 'a version', 32),
    url,
    size: int(f.size, 'File size', 1, 16_000_000),
    sha256: sha,
    sig: text(f.sig, 'a signature', 200),
  });
}

manage.put('/devices/:id', async (c) => {
  const b = await jsonBody(c);
  const row = await c.env.DB.prepare(
    `UPDATE devices SET vehicle_id = ?, move_s = ?, park_s = ?, batch = ?, fw_update = ?, config_rev = config_rev + 1
      WHERE id = ? RETURNING id, config_rev, move_s, park_s, batch, fw_update`,
  )
    .bind(
      optionalId(b.vehicle_id),
      int(b.move_s, 'Seconds between reports while moving', 5, 300),
      int(b.park_s, 'Seconds between reports while parked', 30, 3600),
      int(b.batch, 'Positions per message', 1, 10),
      firmwareFrom(b.fw_update),
      c.req.param('id'),
    )
    .first<DeviceConfigRow>();
  if (!row) return c.json({ error: 'That tracker no longer exists.' }, 404);
  return c.json({ ok: true, sent: await pushConfig(c.env, row) });
});

// Trip history

async function allStops(env: Env): Promise<Stop[]> {
  const { results } = await env.DB.prepare('SELECT stops FROM routes').all<{ stops: string }>();
  return results.flatMap((r) => JSON.parse(r.stops) as Stop[]);
}

manage.get('/trips', async (c) => {
  const day = c.req.query('day') ?? '';
  const start = /^\d{4}-\d{2}-\d{2}$/.test(day) ? Date.parse(`${day}T00:00:00Z`) / 1000 - LAGOS_S : NaN;
  if (Number.isNaN(start)) throw new Invalid('Choose a day.');
  const rows = (await c.env.DB.prepare(
    'SELECT t, lat, lon, spd, ign FROM positions WHERE vehicle_id = ? AND t >= ? AND t < ? ORDER BY t',
  )
    .bind(int(Number(c.req.query('vehicle')), 'Bus', 1, 2 ** 31), start, start + 86400)
    .raw()) as HistoryRow[];
  return c.json({ readings: rows.length, trips: splitTrips(rows, await allStops(c.env)) });
});

// Managers

manage.get('/managers', async (c) => {
  const { results } = await c.env.DB.prepare(
    `SELECT email, name, 1 AS joined FROM users WHERE role = 'manager'
     UNION ALL
     SELECT i.email, '', 0 FROM manager_invites i WHERE NOT EXISTS (SELECT 1 FROM users u WHERE u.email = i.email AND u.role = 'manager')
     ORDER BY email`,
  ).all<{ email: string }>();
  return c.json(results.map((m) => ({ ...m, owner: isOwner(c.env, m.email) })));
});

manage.post('/managers', async (c) => {
  const email = cleanEmail((await jsonBody(c)).email);
  if (!email) throw new Invalid('Enter a full email address.');
  await c.env.DB.batch([
    c.env.DB.prepare('INSERT OR IGNORE INTO manager_invites (email, created_at) VALUES (?, ?)').bind(email, nowSeconds()),
    c.env.DB.prepare("UPDATE users SET role = 'manager' WHERE email = ?").bind(email),
  ]);
  return c.json({ ok: true }, 201);
});

manage.delete('/managers/:email', async (c) => {
  const email = cleanEmail(c.req.param('email'));
  if (!email) throw new Invalid('Enter a full email address.');
  if (isOwner(c.env, email)) return c.json({ error: 'The owner can’t be removed here.' }, 400);
  await c.env.DB.batch([
    c.env.DB.prepare('DELETE FROM manager_invites WHERE email = ?').bind(email),
    c.env.DB.prepare("UPDATE users SET role = 'student' WHERE email = ?").bind(email),
  ]);
  return c.json({ ok: true });
});
