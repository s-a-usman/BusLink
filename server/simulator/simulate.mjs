// Sends pretend buses to the server in the trackers' own message format.
//
//   npm run simulate                      straight to a local server, as the broker would
//   npm run simulate -- --hours 3         first fills in the last 3 hours, for trip history
//   npm run simulate -- --mqtt            through the real broker (MQTT_URL and MQTT_PASSWORDS)
//
// Settings come from the environment: SERVER (default http://localhost:8787) and HOOK_SECRET.
import { existsSync } from 'node:fs';
import { parseArgs } from 'node:util';
import { BUK_ROUTE, Bus } from './drive.mjs';

if (existsSync('.dev.vars')) process.loadEnvFile('.dev.vars');
const { values: args } = parseArgs({
  options: { hours: { type: 'string', default: '0' }, mqtt: { type: 'boolean', default: false } },
});
const SERVER = process.env.SERVER ?? 'http://localhost:8787';

const CITY = [
  { lat: 12.0022, lon: 8.5167 },
  { lat: 11.995, lon: 8.5281 },
  { lat: 11.9833, lon: 8.5402 },
  { lat: 11.9712, lon: 8.5313 },
];

// The demo trackers in seed/demo.sql. BL-004 has no route; BL-005 loses signal now and then.
const fleet = [
  { id: 'BL-001', bus: new Bus({ stops: BUK_ROUTE, seed: 11, start: 0.05 }) },
  { id: 'BL-002', bus: new Bus({ stops: BUK_ROUTE, seed: 22, start: 0.45 }) },
  { id: 'BL-003', bus: new Bus({ stops: BUK_ROUTE, seed: 33, start: 0.8, cruise: 7 }) },
  { id: 'BL-004', bus: new Bus({ stops: CITY, seed: 44 }) },
  { id: 'BL-005', bus: new Bus({ stops: BUK_ROUTE, seed: 55, start: 0.6 }), patchy: true },
].map((u) => ({ ...u, saved: [], lastAt: 0, lostUntil: 0 }));

let publish;
if (args.mqtt) {
  const { default: mqtt } = await import('mqtt');
  const passwords = JSON.parse(process.env.MQTT_PASSWORDS ?? '{}'); // {"BL-001": "..."}
  const clients = {};
  for (const { id } of fleet.filter((u) => passwords[u.id])) {
    const topic = `buslink/v1/${id}/status`;
    clients[id] = await mqtt.connectAsync(process.env.MQTT_URL, {
      clientId: id,
      username: id,
      password: passwords[id],
      will: { topic, payload: '{"v":1,"on":0}', qos: 1, retain: true },
    });
    clients[id].on('message', (t, m) => console.log(`${id} was sent settings: ${m}`));
    await clients[id].subscribeAsync(`buslink/v1/${id}/config`, { qos: 1 });
    await clients[id].publishAsync(topic, '{"v":1,"on":1,"fw":"sim"}', { qos: 1, retain: true });
  }
  publish = (id, payload) => clients[id]?.publishAsync(`buslink/v1/${id}/report`, payload, { qos: 1 });
} else {
  publish = async (id, payload, kind = 'report') => {
    const res = await fetch(`${SERVER}/hooks/emqx`, {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'x-buslink-secret': process.env.HOOK_SECRET ?? '' },
      body: JSON.stringify({ username: id, topic: `buslink/v1/${id}/${kind}`, payload }),
    });
    const answer = await res.json();
    if (!answer.ok) throw new Error(`${id}: ${res.status} ${JSON.stringify(answer)}`);
  };
  for (const { id } of fleet) await publish(id, '{"v":1,"on":1,"fw":"sim"}', 'status');
}

/** One second of one bus. Reports every 10 s moving, two to a message, and every 60 s parked. */
function step(unit, t) {
  const { bus } = unit;
  bus.tick();
  if (unit.patchy && t > unit.lostUntil && bus.rand() < 1 / 900) unit.lostUntil = t + 120 + bus.rand() * 240;
  if (t - unit.lastAt < (bus.ended ? 60 : 10)) return [];
  unit.lastAt = t;
  unit.saved.push(bus.reading(t));
  if (t < unit.lostUntil || (unit.saved.length < 2 && !bus.ended)) return [];
  const messages = [];
  while (unit.saved.length) messages.push(JSON.stringify({ v: 1, r: unit.saved.splice(0, 50) }));
  return messages;
}

const now = () => Math.floor(Date.now() / 1000);
let clock = now() - Math.round(Number(args.hours) * 3600);
if (clock < now()) {
  console.log(`Filling in the last ${args.hours} hours…`);
  const end = now();
  await Promise.all(
    fleet.map(async (unit) => {
      for (let t = clock; t < end; t++) for (const m of step(unit, t)) await publish(unit.id, m);
    }),
  );
  clock = end;
}
console.log('Buses are running. Press Ctrl+C to stop.');
setInterval(async () => {
  for (; clock < now(); clock++) {
    for (const unit of fleet) {
      for (const m of step(unit, clock)) {
        try {
          await publish(unit.id, m);
        } catch (err) {
          console.error(err.message);
        }
      }
    }
  }
}, 1000);
