import { Hono } from 'hono';
import { randomHex, safeEqual, sha256 } from './crypto';
import { type DeviceConfigRow, deviceConfig } from './emqx';
import { type App, jsonBody, nowSeconds } from './env';
import { allow } from './ratelimit';

export const DEVICE_ID = /^[A-Z0-9-]{3,20}$/;

/** What trackers call over HTTPS. Reports come through the broker instead. */
export const device = new Hono<App>();

device.post('/register', async (c) => {
  const body = await jsonBody(c);
  const id = typeof body.device_id === 'string' ? body.device_id : '';
  const code = typeof body.code === 'string' ? body.code.trim().toUpperCase() : '';
  const key = typeof body.key === 'string' ? body.key.toLowerCase() : '';
  const fw = typeof body.fw === 'string' ? body.fw.slice(0, 32) : null;
  if (!DEVICE_ID.test(id) || !/^[0-9a-f]{64}$/.test(key)) return c.json({ error: 'Bad device ID or key.' }, 400);
  if (!(await allow(c.env, `register:${id}`, 20, 3600))) return c.json({ error: 'Too many tries. Wait an hour.' }, 429);

  const now = nowSeconds();
  const row = await c.env.DB.prepare('SELECT * FROM devices WHERE id = ?')
    .bind(id)
    .first<DeviceConfigRow & Record<'setup_hash' | 'key_hash' | 'mqtt_password', string | null> & Record<'setup_expires' | 'registered_at' | 'blocked', number | null>>();
  // Hash even when there is nothing to compare with, so the timing gives nothing away.
  const codeOk = await safeEqual(row?.setup_hash ?? randomHex(32), await sha256(`${id}:${code}`));
  if (!row || row.blocked || !codeOk || (row.setup_expires ?? 0) <= now) {
    return c.json({ error: 'Wrong or expired setup code.' }, 403);
  }
  const keyHash = await sha256(key);
  if (row.registered_at && row.key_hash !== keyHash) return c.json({ error: 'This setup code was already used.' }, 403);
  // The WHERE repeats the check so that two units racing with one code can't both win.
  const claimed = await c.env.DB.prepare(
    `UPDATE devices SET key_hash = ?1, registered_at = COALESCE(registered_at, ?2), fw = COALESCE(?3, fw), seen_at = ?2
      WHERE id = ?4 AND setup_hash = ?5 AND (registered_at IS NULL OR key_hash = ?1)`,
  )
    .bind(keyHash, now, fw, id, row.setup_hash)
    .run();
  if (claimed.meta.changes !== 1) return c.json({ error: 'This setup code was already used.' }, 403);
  return c.json({
    config: deviceConfig(row),
    mqtt: { host: c.env.MQTT_HOST ?? '', port: 8883, username: id, password: row.mqtt_password },
  });
});

device.get('/config', async (c) => {
  const match = /^Bearer ([A-Z0-9-]{3,20}):([0-9a-f]{64})$/.exec(c.req.header('authorization') ?? '');
  const row =
    match &&
    (await c.env.DB.prepare('SELECT * FROM devices WHERE id = ? AND key_hash = ? AND blocked = 0 AND registered_at IS NOT NULL')
      .bind(match[1], await sha256(match[2]))
      .first<DeviceConfigRow>());
  if (!row) return c.json({ error: 'Unknown device or key.' }, 401);
  return c.json(deviceConfig(row));
});
