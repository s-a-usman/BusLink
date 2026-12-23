import { type Env, nowSeconds } from './env';

/** Counts a hit and says whether the key is still within its limit for the window. */
export async function allow(env: Env, key: string, limit: number, windowSeconds: number): Promise<boolean> {
  const now = nowSeconds();
  const row = await env.DB.prepare(
    `INSERT INTO rate_limits (key, window_start, hits) VALUES (?1, ?2, 1)
     ON CONFLICT (key) DO UPDATE SET
       hits = CASE WHEN window_start <= ?2 - ?3 THEN 1 ELSE hits + 1 END,
       window_start = CASE WHEN window_start <= ?2 - ?3 THEN ?2 ELSE window_start END
     RETURNING hits`,
  )
    .bind(key, now, windowSeconds)
    .first<{ hits: number }>();
  return row!.hits <= limit;
}
