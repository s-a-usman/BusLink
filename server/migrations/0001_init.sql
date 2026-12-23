-- Times are Unix seconds, UTC.

CREATE TABLE users (
  id         TEXT PRIMARY KEY,          -- permanent; tickets can attach to it later
  email      TEXT NOT NULL UNIQUE,
  name       TEXT NOT NULL DEFAULT '',
  role       TEXT NOT NULL DEFAULT 'student' CHECK (role IN ('student', 'manager')),
  created_at INTEGER NOT NULL
);

CREATE TABLE sessions (
  token_hash TEXT PRIMARY KEY,
  user_id    TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  expires_at INTEGER NOT NULL
) WITHOUT ROWID;

CREATE TABLE login_codes (
  email      TEXT PRIMARY KEY,
  code_hash  TEXT NOT NULL,
  expires_at INTEGER NOT NULL,
  attempts   INTEGER NOT NULL DEFAULT 0
) WITHOUT ROWID;

CREATE TABLE rate_limits (
  key          TEXT PRIMARY KEY,
  window_start INTEGER NOT NULL,
  hits         INTEGER NOT NULL
) WITHOUT ROWID;

CREATE TABLE manager_invites (
  email      TEXT PRIMARY KEY,
  created_at INTEGER NOT NULL
) WITHOUT ROWID;

CREATE TABLE routes (
  id    INTEGER PRIMARY KEY,
  name  TEXT NOT NULL,
  kind  TEXT NOT NULL CHECK (kind IN ('two_way', 'one_way', 'loop')),
  stops TEXT NOT NULL,                  -- JSON [{name, lat, lon}] in travel order
  path  TEXT NOT NULL DEFAULT '[]'      -- JSON [[lat, lon]]; empty = straight lines between stops
);

CREATE TABLE vehicles (
  id       INTEGER PRIMARY KEY,
  name     TEXT NOT NULL,
  plate    TEXT NOT NULL DEFAULT '',
  public   INTEGER NOT NULL DEFAULT 0,
  route_id INTEGER REFERENCES routes(id) ON DELETE SET NULL
);

CREATE TABLE devices (
  id            TEXT PRIMARY KEY,
  vehicle_id    INTEGER UNIQUE REFERENCES vehicles(id) ON DELETE SET NULL,
  key_hash      TEXT,                   -- NULL until the unit registers
  setup_hash    TEXT,
  setup_expires INTEGER,
  mqtt_password TEXT,                   -- held only while a setup code is open
  registered_at INTEGER,
  blocked       INTEGER NOT NULL DEFAULT 0,
  online        INTEGER,
  fw            TEXT,
  seen_at       INTEGER,
  config_rev    INTEGER NOT NULL DEFAULT 1,
  move_s        INTEGER NOT NULL DEFAULT 10,
  park_s        INTEGER NOT NULL DEFAULT 60,
  batch         INTEGER NOT NULL DEFAULT 2,
  fw_update     TEXT                    -- JSON {ver, url, size, sha256, sig}
);

-- No rowid and no extra index, so each reading costs exactly one row write.
CREATE TABLE positions (
  vehicle_id INTEGER NOT NULL,
  t          INTEGER NOT NULL,
  lat        REAL NOT NULL,
  lon        REAL NOT NULL,
  spd        REAL,
  hdg        REAL,
  sat        INTEGER,
  sig        INTEGER,
  ign        INTEGER,
  bat        INTEGER,
  PRIMARY KEY (vehicle_id, t)
) WITHOUT ROWID;

-- The newest position and arrival estimates, worked out once per report so that
-- a rider's refresh reads one row per bus.
CREATE TABLE vehicle_state (
  vehicle_id INTEGER PRIMARY KEY REFERENCES vehicles(id) ON DELETE CASCADE,
  t          INTEGER NOT NULL,
  lat        REAL NOT NULL,
  lon        REAL NOT NULL,
  spd        REAL,
  hdg        REAL,
  sat        INTEGER,
  sig        INTEGER,
  ign        INTEGER,
  bat        INTEGER,
  progress   TEXT                       -- JSON, see src/progress.ts
);
