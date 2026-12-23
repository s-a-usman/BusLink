import type { Env } from './env';

export interface DeviceConfigRow {
  id: string;
  config_rev: number;
  move_s: number;
  park_s: number;
  batch: number;
  fw_update: string | null;
}

export const deviceConfig = (d: DeviceConfigRow) => ({
  v: 1,
  rev: d.config_rev,
  move_s: d.move_s,
  park_s: d.park_s,
  batch: d.batch,
  fw: d.fw_update ? JSON.parse(d.fw_update) : null,
});

/** Leaves the settings on the broker for the unit. False when they could not be sent. */
export async function pushConfig(env: Env, d: DeviceConfigRow): Promise<boolean> {
  if (!env.EMQX_API_URL || !env.EMQX_APP_ID || !env.EMQX_APP_SECRET) return false;
  try {
    const res = await fetch(`${env.EMQX_API_URL.replace(/\/$/, '')}/publish`, {
      method: 'POST',
      headers: {
        authorization: `Basic ${btoa(`${env.EMQX_APP_ID}:${env.EMQX_APP_SECRET}`)}`,
        'content-type': 'application/json',
      },
      body: JSON.stringify({
        topic: `buslink/v1/${d.id}/config`,
        payload: JSON.stringify(deviceConfig(d)),
        qos: 1,
        retain: true,
      }),
    });
    // 202 means nobody is subscribed right now; the retained copy waits for the unit.
    if (!res.ok) console.error(`EMQX publish answered ${res.status}`);
    return res.ok;
  } catch (err) {
    console.error('EMQX publish failed', err);
    return false;
  }
}
