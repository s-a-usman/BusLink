# BusLink server and website

One Cloudflare Worker with a D1 database. It takes tracker reports from the EMQX broker, works out arrival times, and serves the student map and the manager pages.

```
tracker --MQTT/TLS--> EMQX --HTTPS--> Worker (src/) --> D1
                                        |
                       phones <--HTTPS--+--> public/ (the website)
```

## Run it on your computer

Needs Node 22 or newer.

```
npm install
cp .dev.vars.example .dev.vars     # then put your email in OWNER_EMAILS
npm run dev                        # http://localhost:8787
```

In a second terminal:

```
npm run demo                       # adds five pretend buses, once
npm run simulate -- --hours 3      # drives them, after filling in 3 hours of history
```

Sign-in codes are printed in the first terminal instead of being emailed. Tests: `npm test` and `npm run typecheck`.

## Put it online

1. **Cloudflare.** The site is the Worker `buslink`, at https://buslink.buslink-ng.workers.dev, with the D1 database named in `wrangler.jsonc`. Workers Builds deploys it from `main`: root directory `server`, deploy command `npm run deploy`, and an API token that has *D1: Edit* and *Cloudflare Pages: Edit*, which new build tokens lack. The same command publishes the short public address, https://buslink.pages.dev, from `pages/`: it serves the website files and passes `/api` and `/auth` to the Worker. Trackers and EMQX keep using the Worker's own address. To deploy from a computer instead: `npx wrangler login`, then `npm run deploy`.
2. **EMQX Serverless.** Create a deployment, then:
   - *Access Control > Authorization > All Users*, in this order: allow publish to `buslink/v1/${username}/report`, allow publish to `buslink/v1/${username}/status`, allow subscribe to `buslink/v1/${username}/config`, deny publish and subscribe on `#`. Without the last rule every tracker can read and write everything.
   - *Data Integration*: an HTTP Server connector to the site's address with the header `x-buslink-secret` set to `HOOK_SECRET`. Then a rule with the SQL below and an action that sends `POST` to `/hooks/emqx` with the body below.
   - An API key, for sending settings to trackers.
3. **Google sign-in.** Create an OAuth web client in Google Cloud with the redirect addresses `https://buslink.pages.dev/auth/google/callback` and `https://buslink.buslink-ng.workers.dev/auth/google/callback`.
4. **Secrets.** Set each with `npx wrangler secret put NAME`, or in the Cloudflare dashboard.

```sql
SELECT username, topic, payload FROM "buslink/v1/+/report", "buslink/v1/+/status"
```

```json
{"username": "${username}", "topic": "${topic}", "payload": ${payload}}
```

| Secret | What it is |
| --- | --- |
| `HOOK_SECRET` | A long random string shared with the EMQX connector |
| `OWNER_EMAILS` | Emails that are always managers, separated by commas |
| `GOOGLE_CLIENT_ID`, `GOOGLE_CLIENT_SECRET` | Google sign-in |
| `MQTT_HOST` | The EMQX address trackers connect to |
| `EMQX_API_URL`, `EMQX_APP_ID`, `EMQX_APP_SECRET` | The EMQX API address, ending in `/api/v5`, and its key |
| `GMAIL_ADDRESS`, `GMAIL_APP_PASSWORD` | A Gmail account that sends sign-in codes, and an app password made for it. Gmail allows about 500 emails a day |

Never set `EMAIL_MODE` online: it writes sign-in codes to the log.

## Messages

Trackers log in to EMQX over TLS on port 8883 with their device ID as the username.

| Topic | Direction | Payload |
| --- | --- | --- |
| `buslink/v1/{id}/report` | from tracker, QoS 1 | `{"v":1,"r":[{"t":1766500000,"la":11.9808,"lo":8.48299,"sp":32.5,"hd":270,"sat":9,"sig":18,"ig":1,"bat":0}]}` |
| `buslink/v1/{id}/status` | from tracker, retained | `{"v":1,"on":1,"fw":"1.0.0"}`, with the last will `{"v":1,"on":0}` |
| `buslink/v1/{id}/config` | to tracker, retained | `{"v":1,"rev":3,"move_s":10,"park_s":60,"batch":2,"fw":null}` |

- `t` is GPS time in Unix seconds. `sp` is km/h, `hd` degrees, `sig` raw CSQ (99 = unknown), `ig` ignition, `bat` 1 on the backup battery. Only `t`, `la` and `lo` are required.
- A message holds up to 100 readings, oldest first. Repeats are ignored, so resending is safe. Readings more than 7 days old or 5 minutes ahead are dropped.
- `fw`, when set, is `{"ver","url","size","sha256","sig"}`. The server passes it on without checking the signature; the tracker does that. The host in `url` must answer range requests with HTTP 206, because units download in 64 KB pieces.
- The modem can't mark its last will as retained, so the retained status can still say `"on":1` after a unit loses power. The server treats silence as offline.

First setup is `POST /api/device/register` with `{"device_id","code","key","fw"}`, where `key` is 64 hex digits made on the unit. The answer is `{"config","mqtt":{"host","port","username","password"}}`. Later, `GET /api/device/config` with `Authorization: Bearer {id}:{key}` returns the settings.

EMQX's free tier has no way for a server to add tracker logins, so the manager page shows each new login for someone to add in the EMQX console.

## Staying inside the free limits

A report with two readings writes 3 database rows. Five buses moving 16 hours a day write about 43,000 of D1's 100,000 free rows, and send EMQX about 14,400 messages a day. D1 keeps every position; at this rate that is far below its 5 GB for years.

## Arrival times

`src/progress.ts` places each report on its route's line, works out which way the bus is going, and divides the distance to each stop by the bus's average speed over about the last five minutes. No time is shown when a bus is silent for two minutes, is more than 400 m from its route, or hasn't yet shown its direction. Drawing the real road on the Routes page makes the times better than the straight lines used until then.
