import { connect } from 'cloudflare:sockets';
import type { Env } from './env';
import { sendMail } from './smtp';

const TIMEOUT_MS = 15_000;

export const emailEnabled = (env: Env) =>
  env.EMAIL_MODE === 'console' || Boolean(env.GMAIL_ADDRESS && env.GMAIL_APP_PASSWORD);

export async function sendCode(env: Env, to: string, code: string): Promise<void> {
  if (env.EMAIL_MODE === 'console') {
    console.log(`Sign-in code for ${to}: ${code}`);
    return;
  }
  const socket = connect({ hostname: 'smtp.gmail.com', port: 465 }, { secureTransport: 'on', allowHalfOpen: false });
  let timer: number | null = null;
  try {
    await Promise.race([
      sendMail(socket, {
        user: env.GMAIL_ADDRESS!.trim(),
        password: env.GMAIL_APP_PASSWORD!.replace(/\s/g, ''), // Google shows it in groups of four
        fromName: 'BusLink',
        to,
        subject: `${code} is your BusLink code`,
        text: `Your BusLink sign-in code is ${code}. It works for 10 minutes.\n\nIf you didn't ask for it, ignore this email.\n`,
      }),
      new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error('Mail server took too long')), TIMEOUT_MS);
      }),
    ]);
  } finally {
    clearTimeout(timer);
    await socket.close().catch(() => {});
  }
}
