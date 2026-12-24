import { expect, it } from 'vitest';
import { type Mail, sendMail } from '../src/smtp';

const mail: Mail = { user: 'bus@gmail.com', password: 'abcdabcdabcdabcd', fromName: 'BusLink', to: 'ada@student.edu', subject: '123456 is your BusLink code', text: 'Your code is 123456.\n'.repeat(8) };

/** A pretend mail server that answers each line it is sent. `replies` can override an answer. */
function server(replies: Record<string, string> = {}) {
  const toClient = new TransformStream<Uint8Array, Uint8Array>();
  const out = toClient.writable.getWriter();
  const say = (s: string) => out.write(new TextEncoder().encode(s));
  const heard: string[] = [];
  let inData = false;
  let pending = '';
  const writable = new WritableStream<Uint8Array>({
    write(chunk) {
      pending += new TextDecoder().decode(chunk);
      let end;
      while ((end = pending.indexOf('\r\n')) >= 0) {
        const line = pending.slice(0, end);
        pending = pending.slice(end + 2);
        heard.push(line);
        const verb = inData ? (line === '.' ? '.' : '') : line.split(' ')[0];
        if (!verb) continue;
        inData = verb === 'DATA';
        const normal: Record<string, string> = { EHLO: '250-hello\r\n250-SIZE 100\r\n250 AUTH PLAIN\r\n', AUTH: '235 ok\r\n', DATA: '354 go\r\n', QUIT: '221 bye\r\n' };
        const reply = replies[verb] ?? normal[verb] ?? '250 ok\r\n';
        // Split each reply in two, as a network may.
        void say(reply.slice(0, 5)).then(() => say(reply.slice(5)));
      }
    },
  });
  void say('220 ready\r\n');
  return { socket: { readable: toClient.readable, writable }, heard };
}

it('signs in and sends a message the mail server can read', async () => {
  const { socket, heard } = server();
  await sendMail(socket, mail);
  expect(atob(heard[1].split(' ')[2])).toBe('\0bus@gmail.com\0abcdabcdabcdabcd');
  expect(heard).toEqual(expect.arrayContaining(['MAIL FROM:<bus@gmail.com>', 'RCPT TO:<ada@student.edu>', 'Subject: 123456 is your BusLink code', 'From: BusLink <bus@gmail.com>']));
  const body = heard.slice(heard.indexOf('', 5) + 1, heard.indexOf('.'));
  expect(atob(body.join(''))).toBe(mail.text);
  expect(Math.max(...body.map((l) => l.length))).toBeLessThanOrEqual(76);
});

it('stops when the password or the recipient is refused', async () => {
  await expect(sendMail(server({ AUTH: '535-5.7.8 bad\r\n535 no\r\n' }).socket, mail)).rejects.toThrow(/sign-in: 535/);
  await expect(sendMail(server({ RCPT: '550 no such user\r\n' }).socket, mail)).rejects.toThrow(/recipient: 550/);
});

it('refuses line breaks in headers', async () => {
  await expect(sendMail(server().socket, { ...mail, to: 'a@b.com>\r\nDATA' })).rejects.toThrow(/Line break/);
});
