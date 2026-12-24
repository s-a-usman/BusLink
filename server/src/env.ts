export interface Env {
  DB: D1Database;
  /** Shared with the EMQX HTTP connector. */
  HOOK_SECRET: string;
  /** Comma-separated emails that always sign in as managers. */
  OWNER_EMAILS?: string;
  GOOGLE_CLIENT_ID?: string;
  GOOGLE_CLIENT_SECRET?: string;
  /** "console" prints sign-in codes instead of emailing them. Local work only. */
  EMAIL_MODE?: string;
  /** A Gmail account for sending codes, with an app password rather than its real one. */
  GMAIL_ADDRESS?: string;
  GMAIL_APP_PASSWORD?: string;
  EMQX_API_URL?: string;
  EMQX_APP_ID?: string;
  EMQX_APP_SECRET?: string;
  MQTT_HOST?: string;
}

export interface User {
  id: string;
  email: string;
  name: string;
  role: 'student' | 'manager';
}

export type App = { Bindings: Env; Variables: { user: User } };

export const nowSeconds = () => Math.floor(Date.now() / 1000);

/** The JSON body as an object, or an empty one when it is missing or malformed. */
export async function jsonBody(c: { req: { json: () => Promise<unknown> } }): Promise<Record<string, unknown>> {
  const v = await c.req.json().catch(() => null);
  return v && typeof v === 'object' ? (v as Record<string, unknown>) : {};
}
