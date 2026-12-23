import type { Env } from './env';

export const emailEnabled = (env: Env) =>
  env.EMAIL_MODE === 'console' || Boolean(env.BREVO_API_KEY && env.EMAIL_FROM);

export async function sendCode(env: Env, to: string, code: string): Promise<void> {
  if (env.EMAIL_MODE === 'console') {
    console.log(`Sign-in code for ${to}: ${code}`);
    return;
  }
  const res = await fetch('https://api.brevo.com/v3/smtp/email', {
    method: 'POST',
    headers: { 'api-key': env.BREVO_API_KEY!, 'content-type': 'application/json' },
    body: JSON.stringify({
      sender: { name: 'BusLink', email: env.EMAIL_FROM },
      to: [{ email: to }],
      subject: `${code} is your BusLink code`,
      textContent: `Your BusLink sign-in code is ${code}. It works for 10 minutes.\n\nIf you didn't ask for it, ignore this email.`,
    }),
  });
  if (!res.ok) throw new Error(`Brevo answered ${res.status}: ${(await res.text()).slice(0, 200)}`);
}
