import { Hono } from 'hono';
import { auth, requireManager, requireUser } from './auth';
import { safeEqual } from './crypto';
import { device } from './device';
import { type App, type Env, jsonBody, nowSeconds } from './env';
import { trackOf } from './geo';
import { type Forwarded, ingest } from './ingest';
import { liveBuses } from './live';
import { manage } from './manage';
import { type RouteRow, parseRoute } from './routes';

const app = new Hono<App>();

// Browsers always send Origin with a cross-site write, so a mismatch is another site
// trying to use someone's session. Trackers and the broker send none.
app.use(async (c, next) => {
  const origin = c.req.header('origin');
  if (!['GET', 'HEAD'].includes(c.req.method) && origin && origin !== new URL(c.req.url).origin) {
    return c.json({ error: 'Wrong site.' }, 403);
  }
  await next();
  c.header('cache-control', 'no-store');
});

app.onError((err, c) => {
  console.error(err);
  return c.json({ error: 'Something went wrong. Try again.' }, 500);
});

app.post('/hooks/emqx', async (c) => {
  const given = c.req.header('x-buslink-secret') ?? '';
  if (!c.env.HOOK_SECRET || !(await safeEqual(given, c.env.HOOK_SECRET))) return c.json({ error: 'Wrong secret.' }, 401);
  const msg = await c.req.json<Forwarded>().catch(() => null);
  const result = msg ? await ingest(c.env, msg, nowSeconds()) : { ok: false as const, reason: 'not JSON' };
  if (!result.ok) console.warn(`Refused a message: ${result.reason}`, msg?.topic);
  return c.json(result);
});

app.route('/api/device', device);
app.route('/auth', auth);

app.use('/api/*', requireUser);
app.get('/api/me', (c) => c.json(c.get('user')));
app.put('/api/me', async (c) => {
  const { name } = await jsonBody(c);
  const clean = typeof name === 'string' ? name.trim().slice(0, 100) : '';
  if (!clean) return c.json({ error: 'Enter your name.' }, 400);
  await c.env.DB.prepare('UPDATE users SET name = ? WHERE id = ?').bind(clean, c.get('user').id).run();
  return c.json({ ok: true });
});
app.get('/api/routes', async (c) => {
  const { results } = await c.env.DB.prepare('SELECT * FROM routes ORDER BY name').all<RouteRow>();
  return c.json(
    results.map(parseRoute).map((r) => {
      const track = trackOf(r);
      return { ...r, at: track?.stops ?? [], length: track?.length ?? 0 };
    }),
  );
});
app.get('/api/live', async (c) => {
  const now = nowSeconds();
  return c.json({ now, buses: await liveBuses(c.env, now, c.get('user').role === 'manager') });
});

app.use('/api/manage/*', requireManager);
app.route('/api/manage', manage);

app.all('*', (c) => c.json({ error: 'Not found.' }, 404));

export default {
  fetch: app.fetch,
  /** Nightly: clears out sign-ins, codes and counters that have run out. */
  async scheduled(_event, env) {
    const now = nowSeconds();
    await env.DB.batch([
      env.DB.prepare('DELETE FROM sessions WHERE expires_at <= ?').bind(now),
      env.DB.prepare('DELETE FROM login_codes WHERE expires_at <= ?').bind(now),
      env.DB.prepare('DELETE FROM rate_limits WHERE window_start <= ?').bind(now - 86400),
      env.DB.prepare('UPDATE devices SET mqtt_password = NULL WHERE mqtt_password IS NOT NULL AND setup_expires <= ?').bind(now),
    ]);
  },
} satisfies ExportedHandler<Env>;
