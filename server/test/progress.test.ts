import { describe, expect, it } from 'vitest';
import { BUK_ROUTE, Bus } from '../simulator/drive.mjs';
import type { Route } from '../src/geo';
import { type Progress, advance } from '../src/progress';
import { type HistoryRow, splitTrips } from '../src/trips';

const route: Route = { id: 1, name: 'BUK', kind: 'two_way', stops: BUK_ROUTE, path: [] };

/** Drives a bus for `seconds`, reporting every 10 s, and calls back with each result. */
function drive(bus: Bus, seconds: number, each: (p: Progress | null, t: number) => void, r = route) {
  let p: Progress | null = null;
  for (let t = 1; t <= seconds; t++) {
    bus.tick();
    if (t % 10) continue;
    const m = bus.reading(t);
    p = advance(r, p, { t, lat: m.la, lon: m.lo, spd: m.sp });
    each(p, t);
  }
}

describe('arrival times', () => {
  it('are close to when the simulated bus really arrives', () => {
    const errors: number[] = [];
    for (const seed of [1, 2, 3, 4, 5]) {
      const bus = new Bus({ stops: BUK_ROUTE, seed });
      const guesses: { stop: number; at: number; made: number }[] = [];
      const last = BUK_ROUTE.length - 1;
      drive(bus, 3600, (p, t) => {
        if (!p) throw new Error('left the route');
        for (const g of guesses.splice(0)) {
          if (p.stop === g.stop) errors.push(Math.abs(t - g.at));
          else guesses.push(g);
        }
        const eta = !p.waiting && p.dir === 1 && t % 60 === 0 && p.etas.find(([i]) => i === last);
        if (eta && eta[1] - t < 600) guesses.push({ stop: last, at: eta[1], made: t });
      });
    }
    errors.sort((a, b) => a - b);
    expect(errors.length).toBeGreaterThan(20);
    // Asked up to ten minutes ahead: half within 90 seconds, nine in ten within 4 minutes.
    expect(errors[Math.floor(errors.length * 0.5)]).toBeLessThan(90);
    expect(errors[Math.floor(errors.length * 0.9)]).toBeLessThan(240);
  });

  it('follow the direction the bus is travelling and turn round at the ends', () => {
    const seen = new Set<string>();
    drive(new Bus({ stops: BUK_ROUTE, seed: 7, start: 0.3 }), 7200, (p) => {
      if (!p || p.waiting || p.etas.length === 0) return;
      const stops = p.etas.map(([i]) => i);
      const sorted = [...stops].sort((a, b) => (a - b) * p.dir);
      expect(stops).toEqual(sorted);
      seen.add(`${p.dir}`);
    });
    expect([...seen].sort()).toEqual(['-1', '1']);
  });

  it('are not guessed before the direction is known', () => {
    const p = advance(route, null, { t: 1, lat: 11.97499, lon: 8.45259, spd: 0 });
    expect(p).toMatchObject({ dir: 0, etas: [], stop: 3 });
  });

  it('count from departure while the bus waits at the end', () => {
    const p = advance(route, null, { t: 1_000_000, lat: 11.9808, lon: 8.48299, spd: 0 })!;
    expect(p).toMatchObject({ waiting: true, dir: 1, stop: 0 });
    expect(p.etas[0][0]).toBe(1);
    expect(p.etas[0][1]).toBeLessThan(600);
  });

  it('stop when the bus leaves the route', () => {
    expect(advance(route, null, { t: 1, lat: 12.05, lon: 8.6, spd: 30 })).toBeNull();
  });

  it('wrap round on a loop', () => {
    const loop: Route = {
      id: 2, name: 'Loop', kind: 'loop', path: [],
      stops: [{ name: 'A', lat: 12, lon: 8.5 }, { name: 'B', lat: 12, lon: 8.52 }, { name: 'C', lat: 12.02, lon: 8.52 }],
    };
    const p = advance(loop, null, { t: 0, lat: 12.01, lon: 8.52, spd: 30 })!;
    expect(p.etas.map(([i]) => i)).toEqual([2, 0, 1]);
  });
});

describe('trip history', () => {
  const rows = (seconds: number, options = {}): HistoryRow[] => {
    const bus = new Bus({ stops: BUK_ROUTE, seed: 3, ...options });
    const out: HistoryRow[] = [];
    for (let t = 1; t <= seconds; t++) {
      bus.tick();
      if (t % (bus.ended ? 60 : 10)) continue;
      const m = bus.reading(t);
      out.push([m.t, m.la, m.lo, m.sp, m.ig]);
    }
    return out;
  };

  it('splits a day into runs between the two ends', () => {
    const trips = splitTrips(rows(7200), BUK_ROUTE);
    expect(trips.length).toBeGreaterThanOrEqual(3);
    expect(trips[0]).toMatchObject({ from: 'Old Site', to: 'New Site' });
    expect(trips[1]).toMatchObject({ from: 'New Site', to: 'Old Site' });
    expect(trips[0].km).toBeGreaterThan(6);
    expect(trips[0].km).toBeLessThan(9);
  });

  it('works without an ignition wire', () => {
    const plain = rows(7200, { layover: 700 }).map(([t, la, lo, sp]): HistoryRow => [t, la, lo, sp, null]);
    expect(splitTrips(plain, BUK_ROUTE)[0]).toMatchObject({ from: 'Old Site', to: 'New Site' });
  });

  it('ignores a parked bus whose position wanders', () => {
    const parked = Array.from({ length: 100 }, (_, i): HistoryRow => [i * 60, 11.98 + (i % 3) * 1e-5, 8.48, i % 9 ? 0 : 6, null]);
    expect(splitTrips(parked, [])).toEqual([]);
  });

  it('starts a new trip after a long gap', () => {
    const day = rows(1200);
    const later = day.map(([t, ...rest]): HistoryRow => [t + 9000, ...rest]);
    expect(splitTrips([...day.slice(0, 40), ...later.slice(0, 40)], [])).toHaveLength(2);
  });
});
