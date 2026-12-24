import { Hono, type Context } from 'hono';
import { deleteCookie, getCookie, setCookie } from 'hono/cookie';
import { createMiddleware } from 'hono/factory';
import { base64url, randomHex, safeEqual, sha256, sixDigits } from './crypto';
import { emailEnabled, sendCode } from './email';
import { type App, type Env, type User, jsonBody, nowSeconds } from './env';
import { allow } from './ratelimit';

const SESSION = '__Host-buslink';
const OAUTH = '__Host-buslink-oauth';
const SESSION_S = 90 * 86400;
const CODE_S = 600;
const COOKIE = { path: '/', secure: true, httpOnly: true, sameSite: 'Lax' } as const;

export const cleanEmail = (v: unknown): string | null => {
  if (typeof v !== 'string') return null;
  const email = v.trim().toLowerCase();
  return email.length <= 254 && /^[!#-+\--;=?A-~]+@[a-z0-9.-]+\.[a-z0-9-]+$/.test(email) ? email : null;
};

export const isOwner = (env: Env, email: string) =>
  (env.OWNER_EMAILS ?? '').toLowerCase().split(',').some((e) => e.trim() === email);

/** Finds or creates the account, applies any manager invitation, and starts a session. */
async function signIn(c: Context<App>, email: string, name: string): Promise<User> {
  const now = nowSeconds();
  const invited =
    isOwner(c.env, email) ||
    (await c.env.DB.prepare('SELECT 1 FROM manager_invites WHERE email = ?').bind(email).first()) !== null;
  const user = (await c.env.DB.prepare(
    `INSERT INTO users (id, email, name, role, created_at) VALUES (?, ?, ?, ?, ?)
     ON CONFLICT (email) DO UPDATE SET
       name = CASE WHEN excluded.name <> '' THEN excluded.name ELSE name END,
       role = excluded.role
     RETURNING id, email, name, role`,
  )
    .bind(crypto.randomUUID(), email, name.slice(0, 100), invited ? 'manager' : 'student', now)
    .first<User>())!;

  const token = randomHex(32);
  await c.env.DB.batch([
    c.env.DB.prepare('DELETE FROM sessions WHERE user_id = ? AND expires_at < ?').bind(user.id, now),
    c.env.DB.prepare('INSERT INTO sessions (token_hash, user_id, expires_at) VALUES (?, ?, ?)').bind(
      await sha256(token),
      user.id,
      now + SESSION_S,
    ),
  ]);
  setCookie(c, SESSION, token, { ...COOKIE, maxAge: SESSION_S });
  return user;
}

export const requireUser = createMiddleware<App>(async (c, next) => {
  const token = getCookie(c, SESSION);
  const user =
    token &&
    (await c.env.DB.prepare(
      `SELECT u.id, u.email, u.name, u.role FROM sessions s JOIN users u ON u.id = s.user_id
        WHERE s.token_hash = ? AND s.expires_at > ?`,
    )
      .bind(await sha256(token), nowSeconds())
      .first<User>());
  if (!user) return c.json({ error: 'Please sign in.' }, 401);
  c.set('user', user);
  await next();
});

export const requireManager = createMiddleware<App>(async (c, next) => {
  if (c.get('user').role !== 'manager') return c.json({ error: 'This page is for managers.' }, 403);
  await next();
});

export const auth = new Hono<App>();

auth.get('/options', (c) =>
  c.json({ google: Boolean(c.env.GOOGLE_CLIENT_ID && c.env.GOOGLE_CLIENT_SECRET), email: emailEnabled(c.env) }),
);

auth.post('/email/start', async (c) => {
  if (!emailEnabled(c.env)) return c.json({ error: 'Email sign-in is not set up.' }, 404);
  const email = cleanEmail((await jsonBody(c)).email);
  if (!email) return c.json({ error: 'Enter a full email address.' }, 400);
  const ip = c.req.header('cf-connecting-ip') ?? 'local';
  // Mobile networks put many people behind one address, so the per-address limit is loose.
  if (!(await allow(c.env, `code:${email}`, 4, 900)) || !(await allow(c.env, `code-ip:${ip}`, 60, 3600))) {
    return c.json({ error: 'Too many codes requested. Try again in 15 minutes.' }, 429);
  }
  // Gmail stops sending for a day after about 500.
  if (!(await allow(c.env, 'code-all', 450, 86400))) {
    return c.json({ error: 'Email sign-in is full for today. Use Google, or try tomorrow.' }, 429);
  }
  const code = sixDigits();
  await c.env.DB.prepare(
    `INSERT INTO login_codes (email, code_hash, expires_at) VALUES (?, ?, ?)
     ON CONFLICT (email) DO UPDATE SET code_hash = excluded.code_hash, expires_at = excluded.expires_at, attempts = 0`,
  )
    .bind(email, await sha256(`${email}:${code}`), nowSeconds() + CODE_S)
    .run();
  try {
    await sendCode(c.env, email, code);
  } catch (err) {
    console.error(err);
    return c.json({ error: 'The code could not be sent. Try again in a minute.' }, 502);
  }
  return c.json({ ok: true });
});

auth.post('/email/verify', async (c) => {
  const body = await jsonBody(c);
  const email = cleanEmail(body.email);
  const code = typeof body.code === 'string' ? body.code.replace(/\s/g, '') : '';
  if (!email || !/^\d{6}$/.test(code)) return c.json({ error: 'Enter the 6 digits from the email.' }, 400);
  // Counting the try before checking it means parallel guesses can't slip past the limit.
  const row = await c.env.DB.prepare(
    'UPDATE login_codes SET attempts = attempts + 1 WHERE email = ? AND expires_at > ? AND attempts < 5 RETURNING code_hash',
  )
    .bind(email, nowSeconds())
    .first<{ code_hash: string }>();
  if (!row || !(await safeEqual(row.code_hash, await sha256(`${email}:${code}`)))) {
    return c.json({ error: 'That code is wrong or has expired.' }, 400);
  }
  const used = await c.env.DB.prepare('DELETE FROM login_codes WHERE email = ? AND code_hash = ?')
    .bind(email, row.code_hash)
    .run();
  if (used.meta.changes !== 1) return c.json({ error: 'That code was already used.' }, 400);
  const user = await signIn(c, email, '');
  return c.json({ role: user.role, name: user.name });
});

const callbackUrl = (c: Context<App>) => new URL('/auth/google/callback', c.req.url).toString();

auth.get('/google/start', async (c) => {
  if (!c.env.GOOGLE_CLIENT_ID || !c.env.GOOGLE_CLIENT_SECRET) return c.redirect('/?problem=google');
  const state = randomHex(16);
  const nonce = randomHex(16);
  const verifier = randomHex(32);
  setCookie(c, OAUTH, `${state}.${nonce}.${verifier}`, { ...COOKIE, maxAge: 600 });
  const challenge = base64url(
    new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(verifier))),
  );
  const url = new URL('https://accounts.google.com/o/oauth2/v2/auth');
  url.search = new URLSearchParams({
    client_id: c.env.GOOGLE_CLIENT_ID,
    redirect_uri: callbackUrl(c),
    response_type: 'code',
    scope: 'openid email profile',
    state,
    nonce,
    code_challenge: challenge,
    code_challenge_method: 'S256',
    prompt: 'select_account',
  }).toString();
  return c.redirect(url.toString());
});

auth.get('/google/callback', async (c) => {
  const [state, nonce, verifier] = (getCookie(c, OAUTH) ?? '').split('.');
  deleteCookie(c, OAUTH, COOKIE);
  const code = c.req.query('code');
  if (!code || !state || !verifier || c.req.query('state') !== state) return c.redirect('/?problem=google');
  const res = await fetch('https://oauth2.googleapis.com/token', {
    method: 'POST',
    body: new URLSearchParams({
      code,
      client_id: c.env.GOOGLE_CLIENT_ID!,
      client_secret: c.env.GOOGLE_CLIENT_SECRET!,
      redirect_uri: callbackUrl(c),
      grant_type: 'authorization_code',
      code_verifier: verifier,
    }),
  });
  if (!res.ok) {
    console.error(`Google token exchange answered ${res.status}`);
    return c.redirect('/?problem=google');
  }
  // The token comes straight from Google over TLS, so its signature needs no separate check.
  const { id_token } = await res.json<{ id_token: string }>();
  const part = id_token.split('.')[1].replace(/-/g, '+').replace(/_/g, '/');
  const claims = JSON.parse(new TextDecoder().decode(Uint8Array.from(atob(part), (ch) => ch.charCodeAt(0))));
  const email = cleanEmail(claims.email);
  const valid =
    ['https://accounts.google.com', 'accounts.google.com'].includes(claims.iss) &&
    claims.aud === c.env.GOOGLE_CLIENT_ID &&
    claims.exp > nowSeconds() &&
    claims.nonce === nonce &&
    claims.email_verified === true;
  if (!valid || !email) return c.redirect('/?problem=google');
  const user = await signIn(c, email, typeof claims.name === 'string' ? claims.name : '');
  return c.redirect(user.role === 'manager' ? '/manage' : '/');
});

auth.post('/signout', async (c) => {
  const token = getCookie(c, SESSION);
  if (token) await c.env.DB.prepare('DELETE FROM sessions WHERE token_hash = ?').bind(await sha256(token)).run();
  deleteCookie(c, SESSION, COOKIE);
  return c.json({ ok: true });
});

auth.post('/delete-account', requireUser, async (c) => {
  const { id, email } = c.get('user');
  await c.env.DB.batch([
    c.env.DB.prepare('DELETE FROM sessions WHERE user_id = ?').bind(id),
    c.env.DB.prepare('DELETE FROM login_codes WHERE email = ?').bind(email),
    c.env.DB.prepare('DELETE FROM rate_limits WHERE key = ?').bind(`code:${email}`),
    c.env.DB.prepare('DELETE FROM users WHERE id = ?').bind(id),
  ]);
  deleteCookie(c, SESSION, COOKIE);
  return c.json({ ok: true });
});
