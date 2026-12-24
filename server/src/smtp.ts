export interface Mail {
  user: string;
  password: string;
  fromName: string;
  to: string;
  subject: string;
  text: string;
}

/** The parts of a TCP socket this needs, so tests can stand in for a mail server. */
export interface Duplex {
  readable: ReadableStream<Uint8Array>;
  writable: WritableStream<Uint8Array>;
}

const base64 = (s: string) => btoa(String.fromCharCode(...new TextEncoder().encode(s)));

/** Sends one plain-text email over an encrypted connection to a mail server. */
export async function sendMail(socket: Duplex, mail: Mail): Promise<void> {
  if (/[\r\n]/.test(mail.user + mail.fromName + mail.to + mail.subject)) throw new Error('Line break in an email header');
  const reader = socket.readable.getReader();
  const writer = socket.writable.getWriter();
  const decoder = new TextDecoder();
  let buffer = '';

  /** Reads one reply, which may run over several lines: "250-..." continues, "250 ..." ends. */
  const expect = async (code: number, step: string) => {
    for (;;) {
      const reply = /^(?:\d{3}-[^\n]*\n)*(\d{3})(?: [^\n]*)?\r?\n/.exec(buffer);
      if (reply) {
        buffer = buffer.slice(reply[0].length);
        if (Number(reply[1]) !== code) throw new Error(`Mail server refused ${step}: ${reply[0].trim().slice(0, 200)}`);
        return;
      }
      const { value, done } = await reader.read();
      if (done) throw new Error(`Mail server hung up during ${step}`);
      buffer += decoder.decode(value, { stream: true });
    }
  };
  const send = (line: string) => writer.write(new TextEncoder().encode(`${line}\r\n`));

  await expect(220, 'the greeting');
  await send('EHLO buslink');
  await expect(250, 'EHLO');
  await send(`AUTH PLAIN ${base64(`\0${mail.user}\0${mail.password}`)}`);
  await expect(235, 'the sign-in');
  await send(`MAIL FROM:<${mail.user}>`);
  await expect(250, 'the sender');
  await send(`RCPT TO:<${mail.to}>`);
  await expect(250, 'the recipient');
  await send('DATA');
  await expect(354, 'the message');
  await send(
    [
      `From: ${mail.fromName} <${mail.user}>`,
      `To: <${mail.to}>`,
      `Subject: ${mail.subject}`,
      `Date: ${new Date().toUTCString().replace('GMT', '+0000')}`,
      `Message-ID: <${crypto.randomUUID()}@${mail.user.split('@')[1]}>`,
      'MIME-Version: 1.0',
      'Content-Type: text/plain; charset=utf-8',
      'Content-Transfer-Encoding: base64',
      '',
      base64(mail.text).replace(/.{76}/g, '$&\r\n'),
      '.',
    ].join('\r\n'),
  );
  await expect(250, 'the message');
  await send('QUIT');
}
