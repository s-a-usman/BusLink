import { env, exports } from 'cloudflare:workers';
import { beforeEach, describe, expect, it, vi } from 'vitest';

const db = (env as unknown as { DB: D1Database }).DB;
const worker = (exports as unknown as { default: Fetcher }).default;
const SITE = 'https://buslink.test';
const now = () => Math.floor(Date.now() / 1000);

let ip = 0;
async function call(path: string, options: { method?: string; body?: unknown; cookie?: string; headers?: Record<string, string> } = {}) {
  const res = await worker.fetch(SITE + path, {
    method: options.method ?? (options.body === undefined ? 'GET' : 'POST'),
    headers: {
      ...(options.body === undefined ? {} : { 'content-type': 'application/json' }),
      ...(options.cookie ? { cookie: options.cookie } : {}),
      'cf-connecting-ip': `10.0.0.${ip}`,
      ...options.headers,
    },
    body: options.body === undefined ? undefined : JSON.stringify(options.body),
    redirect: 'manual',
  });
  const text = await res.text();
  return { status: res.status, json: text.startsWith('{') || text.startsWith('[') ? JSON.parse(text) : null, res };
}

async function signIn(email: string) {
  const log = vi.spyOn(console, 'log').mockImplementation(() => {});
  await call('/auth/email/start', { body: { email } });
  const code = /: (\d{6})$/.exec(log.mock.calls.at(-1)![0])![1];
  log.mockRestore();
  const done = await call('/auth/email/verify', { body: { email, code } });
  return { code, role: done.json.role, cookie: done.res.headers.get('set-cookie')!.split(';')[0] };
}

const hook = (id: string, kind: string, payload: unknown, extra = {}) =>
  call('/hooks/emqx', {
    body: { username: id, topic: `buslink/v1/${id}/${kind}`, payload: JSON.stringify(payload), ...extra },
    headers: { 'x-buslink-secret': 'test-secret' },
  });
const reading = (t: number, more = {}) => ({ t, la: 11.97499, lo: 8.45259, sp: 20, hd: 270, sat: 9, sig: 18, ...more });

const KEY = 'ab'.repeat(32);
let manager: string;

/** A public bus on the BUK route with a registered tracker, all through the real API. */
async function busWithTracker(id = 'BL-001') {
  const vehicle = (await call('/api/manage/vehicles', { cookie: manager, body: { name: `Bus ${id}`, public: true, route_id: 1 } })).json.id;
  const setup = (await call('/api/manage/devices', { cookie: manager, body: { id, vehicle_id: vehicle } })).json;
  const reg = await call('/api/device/register', { body: { device_id: id, code: setup.code, key: KEY, fw: '1.0.0' } });
  expect(reg.status).toBe(200);
  return { vehicle, setup, reg: reg.json };
}

beforeEach(async () => {
  ip++;
  await db.batch(
    ['sessions', 'users', 'login_codes', 'rate_limits', 'manager_invites', 'devices', 'vehicle_state', 'positions', 'vehicles'].map((t) =>
      db.prepare(`DELETE FROM ${t}`),
    ),
  );
  manager = (await signIn('owner@example.com')).cookie;
});

describe('sign-in', () => {
  it('makes the owner a manager and everyone else a student', async () => {
    expect((await call('/api/me', { cookie: manager })).json.role).toBe('manager');
    const student = await signIn('Ada@Student.edu ');
    expect(student.role).toBe('student');
    expect((await call('/api/me', { cookie: student.cookie })).json.email).toBe('ada@student.edu');
  });

  it('keeps everything behind it', async () => {
    for (const path of ['/api/me', '/api/live', '/api/routes', '/api/manage/vehicles']) {
      expect((await call(path)).status, path).toBe(401);
    }
    const { cookie } = await signIn('ada@student.edu');
    expect((await call('/api/live', { cookie })).status).toBe(200);
    for (const path of ['vehicles', 'devices', 'managers', 'trips?vehicle=1&day=2026-12-23']) {
      expect((await call(`/api/manage/${path}`, { cookie })).status, path).toBe(403);
    }
    expect((await call('/api/manage/managers', { cookie, body: { email: 'ada@student.edu' } })).status).toBe(403);
  });

  it('refuses a used code, a wrong code and more than five guesses', async () => {
    const { code } = await signIn('ada@student.edu');
    expect((await call('/auth/email/verify', { body: { email: 'ada@student.edu', code } })).status).toBe(400);
    const log = vi.spyOn(console, 'log').mockImplementation(() => {});
    await call('/auth/email/start', { body: { email: 'bee@student.edu' } });
    const right = /: (\d{6})$/.exec(log.mock.calls.at(-1)![0])![1];
    log.mockRestore();
    const wrong = right === '000000' ? '000001' : '000000';
    for (let i = 0; i < 5; i++) await call('/auth/email/verify', { body: { email: 'bee@student.edu', code: wrong } });
    expect((await call('/auth/email/verify', { body: { email: 'bee@student.edu', code: right } })).status).toBe(400);
  });

  it('limits how many codes one address can be sent', async () => {
    const statuses = [];
    vi.spyOn(console, 'log').mockImplementation(() => {});
    for (let i = 0; i < 6; i++) statuses.push((await call('/auth/email/start', { body: { email: 'cy@student.edu' } })).status);
    vi.restoreAllMocks();
    expect(statuses).toEqual([200, 200, 200, 200, 429, 429]);
  });

  it('asks a new email user for a name and keeps it', async () => {
    const { cookie } = await signIn('ada@student.edu');
    expect((await call('/api/me', { cookie })).json.name).toBe('');
    expect((await call('/api/me', { method: 'PUT', cookie, body: { name: ' ' } })).status).toBe(400);
    await call('/api/me', { method: 'PUT', cookie, body: { name: ' Ada Bello ' } });
    expect((await signIn('ada@student.edu')).cookie).not.toBe(cookie);
    expect((await call('/api/me', { cookie })).json.name).toBe('Ada Bello');
  });

  it('refuses addresses that could smuggle in mail commands', async () => {
    for (const email of ['a@b.com>\r\nRCPT TO:<x@y.com', 'a b@c.com', '<a@b.com>', 'a@b.com,c@d.com', 'é@b.com']) {
      expect((await call('/auth/email/start', { body: { email } })).status, email).toBe(400);
    }
    vi.spyOn(console, 'log').mockImplementation(() => {});
    for (const email of ["o'neil+bus@mail.buk.edu.ng", 'a.b-c_d@x.co']) {
      expect((await call('/auth/email/start', { body: { email } })).status, email).toBe(200);
    }
    vi.restoreAllMocks();
  });

  it('refuses writes from another site', async () => {
    const res = await call('/auth/signout', { method: 'POST', cookie: manager, headers: { origin: 'https://evil.test' } });
    expect(res.status).toBe(403);
    expect((await call('/api/me', { cookie: manager })).status).toBe(200);
  });

  it('signs out, and deletes an account', async () => {
    const { cookie } = await signIn('ada@student.edu');
    await call('/auth/delete-account', { method: 'POST', cookie });
    expect((await call('/api/me', { cookie })).status).toBe(401);
    expect(await db.prepare("SELECT count(*) AS n FROM users WHERE email = 'ada@student.edu'").first('n')).toBe(0);
    await call('/auth/signout', { method: 'POST', cookie: manager });
    expect((await call('/api/me', { cookie: manager })).status).toBe(401);
  });

  it('gives and takes away the manager role', async () => {
    const ada = await signIn('ada@student.edu');
    await call('/api/manage/managers', { cookie: manager, body: { email: 'ada@student.edu' } });
    expect((await call('/api/manage/vehicles', { cookie: ada.cookie })).status).toBe(200);
    await call('/api/manage/managers/ada%40student.edu', { method: 'DELETE', cookie: manager });
    expect((await call('/api/manage/vehicles', { cookie: ada.cookie })).status).toBe(403);
    expect((await call('/api/manage/managers/owner%40example.com', { method: 'DELETE', cookie: manager })).status).toBe(400);
  });

  it('rejects a Google callback whose state does not match', async () => {
    const res = await call('/auth/google/callback?code=x&state=forged', { cookie: '__Host-buslink-oauth=real.nonce.verifier' });
    expect(res.res.headers.get('location')).toBe('/?problem=google');
  });
});

describe('tracker registration', () => {
  it('hands over settings and the broker login, and may be retried', async () => {
    const { setup, reg } = await busWithTracker();
    expect(reg).toEqual({
      config: { v: 1, rev: 1, move_s: 10, park_s: 60, batch: 2, fw: null },
      mqtt: { host: 'broker.example.com', port: 8883, username: 'BL-001', password: setup.password },
    });
    const again = await call('/api/device/register', { body: { device_id: 'BL-001', code: setup.code, key: KEY } });
    expect(again.json).toEqual(reg);
  });

  it('refuses a second unit, a wrong code and an expired one', async () => {
    const { setup } = await busWithTracker();
    const post = (code: string, key: string) => call('/api/device/register', { body: { device_id: 'BL-001', code, key } });
    expect((await post(setup.code, 'cd'.repeat(32))).status).toBe(403);
    expect((await post('AAAAAAAA', KEY)).status).toBe(403);
    await db.prepare('UPDATE devices SET setup_expires = 1').run();
    expect((await post(setup.code, KEY)).status).toBe(403);
  });

  it('serves settings to the right key only', async () => {
    await busWithTracker();
    const get = (key: string) => call('/api/device/config', { headers: { authorization: `Bearer BL-001:${key}` } });
    expect((await get(KEY)).json.move_s).toBe(10);
    expect((await get('cd'.repeat(32))).status).toBe(401);
  });

  it('sends changed settings with a higher revision', async () => {
    const { vehicle } = await busWithTracker();
    const fw = { ver: '1.1.0', url: 'https://example.com/fw.bin', size: 1000, sha256: 'EF'.repeat(32), sig: 'MEUC' };
    const put = await call('/api/manage/devices/BL-001', {
      method: 'PUT', cookie: manager, body: { vehicle_id: vehicle, move_s: 15, park_s: 120, batch: 1, fw_update: fw },
    });
    expect(put.json).toEqual({ ok: true, sent: false }); // no broker is set up in tests
    const got = await call('/api/device/config', { headers: { authorization: `Bearer BL-001:${KEY}` } });
    expect(got.json).toEqual({ v: 1, rev: 2, move_s: 15, park_s: 120, batch: 1, fw: { ...fw, sha256: 'ef'.repeat(32) } });
  });
});

describe('reports', () => {
  it('need the shared secret', async () => {
    const res = await call('/hooks/emqx', { body: {}, headers: { 'x-buslink-secret': 'guess' } });
    expect(res.status).toBe(401);
  });

  it('put a bus on the map with arrival times', async () => {
    await busWithTracker();
    const t = now();
    await hook('BL-001', 'report', { v: 1, r: [reading(t - 40, { la: 11.98055, lo: 8.46682 }), reading(t - 1)] });
    const { cookie } = await signIn('ada@student.edu');
    const { buses } = (await call('/api/live', { cookie })).json;
    expect(buses).toHaveLength(1);
    expect(buses[0]).toMatchObject({ name: 'Bus BL-001', t: t - 1, status: 'moving', progress: { dir: 1 } });
    expect(buses[0].progress.etas.map(([i]: number[]) => i)).toEqual([4, 5, 6, 7]);
  });

  it('are stored once however often they are sent', async () => {
    await busWithTracker();
    const t = now();
    const message = { v: 1, r: [reading(t - 20), reading(t - 10)] };
    expect((await hook('BL-001', 'report', message)).json).toEqual({ ok: true, stored: 2, dropped: 0 });
    expect((await hook('BL-001', 'report', message)).json).toEqual({ ok: true, stored: 0, dropped: 0 });
  });

  it('that were saved offline fill history without moving the bus back', async () => {
    await busWithTracker();
    const t = now();
    await hook('BL-001', 'report', { v: 1, r: [reading(t - 5)] });
    await hook('BL-001', 'report', { v: 1, r: [reading(t - 900), reading(t - 890)] });
    expect((await call('/api/live', { cookie: manager })).json.buses[0].t).toBe(t - 5);
    expect(await db.prepare('SELECT count(*) AS n FROM positions').first('n')).toBe(3);
  });

  it('accept missing optional fields and drop impossible readings', async () => {
    await busWithTracker();
    const t = now();
    const r = [{ t, la: 11.97, lo: 8.45 }, reading(t - 8 * 86400), reading(t + 3600), reading(t - 1, { la: 0, lo: 0 }), reading(t - 2, { la: '11' }), null];
    expect((await hook('BL-001', 'report', { v: 1, r })).json).toEqual({ ok: true, stored: 1, dropped: 5 });
    expect((await call('/api/live', { cookie: manager })).json.buses[0]).toMatchObject({ ign: null, spd: null });
  });

  it('from unknown, blocked, unregistered or impersonated trackers are refused', async () => {
    await busWithTracker();
    await busWithTracker('BL-002');
    const message = { v: 1, r: [reading(now())] };
    expect((await hook('BL-999', 'report', message)).json.ok).toBe(false);
    expect((await hook('BL-001', 'report', message, { username: 'BL-002' })).json.ok).toBe(false);
    expect((await hook('BL-001', 'report', message, { payload: '{bad' })).json.ok).toBe(false);
    await call('/api/manage/devices/BL-001/block', { cookie: manager, body: { blocked: true } });
    expect((await hook('BL-001', 'report', message)).json.ok).toBe(false);
    expect((await hook('BL-002', 'report', message)).json.ok).toBe(true);
    await call('/api/manage/devices/BL-002/setup', { method: 'POST', cookie: manager });
    expect((await hook('BL-002', 'report', message)).json.ok).toBe(false);
  });

  it('go quiet: the bus shows as offline with no arrival times', async () => {
    await busWithTracker();
    const t = now();
    await hook('BL-001', 'report', { v: 1, r: [reading(t - 300, { la: 11.98055, lo: 8.46682 }), reading(t - 200)] });
    expect((await call('/api/live', { cookie: manager })).json.buses[0]).toMatchObject({ status: 'offline', progress: null });
  });

  it('update online state and firmware version', async () => {
    await busWithTracker();
    await hook('BL-001', 'status', { v: 1, on: 1, fw: '1.2.0' });
    expect((await call('/api/manage/devices', { cookie: manager })).json[0]).toMatchObject({ online: 1, fw: '1.2.0' });
    await hook('BL-001', 'status', { v: 1, on: 0 });
    expect((await call('/api/manage/devices', { cookie: manager })).json[0]).toMatchObject({ online: 0, fw: '1.2.0' });
  });
});

describe('manager pages', () => {
  it('hide private buses from students', async () => {
    const { vehicle } = await busWithTracker();
    await hook('BL-001', 'report', { v: 1, r: [reading(now())] });
    await call(`/api/manage/vehicles/${vehicle}`, { method: 'PUT', cookie: manager, body: { name: 'Bus 1', public: false, route_id: 1 } });
    const { cookie } = await signIn('ada@student.edu');
    expect((await call('/api/live', { cookie })).json.buses).toEqual([]);
    expect((await call('/api/live', { cookie: manager })).json.buses).toHaveLength(1);
  });

  it('allow one tracker per bus', async () => {
    const { vehicle } = await busWithTracker();
    const res = await call('/api/manage/devices', { cookie: manager, body: { id: 'BL-002', vehicle_id: vehicle } });
    expect(res.status).toBe(409);
    expect(res.json.error).toMatch(/already has a tracker/);
  });

  it('add, change and delete a route', async () => {
    const stops = [{ name: 'A', lat: 12, lon: 8.5 }, { name: 'B', lat: 12.01, lon: 8.51 }];
    const { id } = (await call('/api/manage/routes', { cookie: manager, body: { name: 'City', kind: 'loop', stops } })).json;
    expect((await call('/api/manage/routes', { cookie: manager, body: { name: 'Bad', kind: 'loop', stops: stops.slice(1) } })).status).toBe(400);
    const vehicle = (await call('/api/manage/vehicles', { cookie: manager, body: { name: 'X', route_id: id } })).json.id;
    await call(`/api/manage/routes/${id}`, { method: 'PUT', cookie: manager, body: { name: 'City 2', kind: 'one_way', stops } });
    expect((await call('/api/routes', { cookie: manager })).json.find((r: { id: number }) => r.id === id)).toMatchObject({ name: 'City 2', kind: 'one_way' });
    await call(`/api/manage/routes/${id}`, { method: 'DELETE', cookie: manager });
    const left = (await call('/api/manage/vehicles', { cookie: manager })).json.find((v: { id: number }) => v.id === vehicle);
    expect(left.route_id).toBeNull();
  });

  it('show trips for a Lagos day', async () => {
    const { vehicle } = await busWithTracker();
    // 00:30 in Lagos on the day before yesterday is 23:30 UTC the day before that.
    const midnight = Math.floor(now() / 86400) * 86400 - 2 * 86400 - 3600;
    const day = new Date((midnight + 3600) * 1000).toISOString().slice(0, 10);
    const r = Array.from({ length: 40 }, (_, i) => reading(midnight + 1800 + i * 10, { lo: 8.48 - i * 0.0005 }));
    expect((await hook('BL-001', 'report', { v: 1, r })).json.stored).toBe(40);
    const got = (await call(`/api/manage/trips?vehicle=${vehicle}&day=${day}`, { cookie: manager })).json;
    expect(got.readings).toBe(40);
    expect(got.trips).toHaveLength(1);
    expect(got.trips[0].start).toBe(midnight + 1800);
  });
});
