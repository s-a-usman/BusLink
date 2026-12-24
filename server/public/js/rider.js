import { ago, api, clock, formDialog, h, openDialog } from './ui.js';

const $ = (id) => document.getElementById(id);
const REFRESH_MS = 10000;

/* ---------- Signing in ---------- */

async function showSignIn() {
  $('app').hidden = true;
  $('signin').hidden = false;
  const problem = (text) => {
    $('problem').textContent = text;
    $('problem').hidden = !text;
  };
  if (new URLSearchParams(location.search).has('problem')) {
    problem('Google sign-in didn’t finish. Please try again.');
    history.replaceState(null, '', '/');
  }
  let ways = {};
  try {
    ways = await api('/auth/options');
    if (!ways.google && !ways.email) problem('Sign-in isn’t set up yet.');
  } catch (err) {
    problem(err.message);
  }
  $('google').hidden = !ways.google;
  $('email-form').hidden = !ways.email;
  $('or').hidden = !(ways.google && ways.email);

  const submit = (form, action) => {
    form.onsubmit = async (e) => {
      e.preventDefault();
      const button = form.querySelector('button');
      button.disabled = true;
      problem('');
      try {
        await action();
      } catch (err) {
        problem(err.message);
      }
      button.disabled = false;
    };
  };
  const enter = (role) => {
    location.href = role === 'manager' ? '/manage' : '/';
  };
  const sendCode = async () => {
    await api('/auth/email/start', { email: $('email').value });
    $('code').value = '';
  };
  const codeStep = (on) => {
    $('code-form').hidden = !on;
    $('email-form').hidden = on;
    $('google').hidden = on || !ways.google;
    $('or').hidden = on || !(ways.google && ways.email);
    $(on ? 'code' : 'email').focus();
  };
  submit($('email-form'), async () => {
    await sendCode();
    $('sent-to').textContent = $('email').value.trim();
    codeStep(true);
  });
  submit($('code-form'), async () => {
    const { role, name } = await api('/auth/email/verify', { email: $('email').value, code: $('code').value });
    if (name) return enter(role);
    // Google supplies a name; a first sign-in by email has to ask for one.
    $('code-form').hidden = true;
    $('name-form').hidden = false;
    $('name').focus();
    submit($('name-form'), async () => {
      await api('/api/me', { name: $('name').value }, 'PUT');
      enter(role);
    });
  });
  $('resend').onclick = async () => {
    $('resend').disabled = true;
    problem('');
    try {
      await sendCode();
      $('resend').textContent = 'New code sent';
    } catch (err) {
      problem(err.message);
    }
    setTimeout(() => {
      $('resend').disabled = false;
      $('resend').textContent = 'Send a new code';
    }, 30000);
  };
  $('other-email').onclick = () => codeStep(false);
}

/* ---------- The live map ---------- */

const state = {
  me: null, routes: [], buses: [], skew: 0, loadedAt: 0,
  route: null, dir: 1, stop: null, failed: false,
};
let view = null; // the map, once it has loaded
const markers = new Map();

const now = () => Date.now() / 1000 + state.skew;
const remember = () => {
  try {
    localStorage.setItem('buslink', JSON.stringify({ route: state.route?.id, dir: state.dir, stop: state.stop }));
  } catch {}
};

async function start(me) {
  state.me = me;
  $('app').hidden = false;
  $('account').textContent = (me.name || me.email)[0].toUpperCase();
  $('account').onclick = showAccount;
  $('grip').onclick = () => {
    const closed = $('sheet').classList.toggle('closed');
    $('grip').setAttribute('aria-expanded', String(!closed));
  };
  state.routes = (await api('/api/routes')).filter((r) => r.length > 0);
  let saved = {};
  try {
    saved = JSON.parse(localStorage.getItem('buslink')) ?? {};
  } catch {}
  state.route = state.routes.find((r) => r.id === saved.route) ?? state.routes[0] ?? null;
  state.dir = saved.dir === -1 && state.route?.kind === 'two_way' ? -1 : 1;
  state.stop = Number.isInteger(saved.stop) && saved.stop < (state.route?.stops.length ?? 0) ? saved.stop : null;
  await refresh();
  // On a first visit, open on the direction that has buses.
  const going = (d) => state.buses.some((b) => b.route_id === state.route?.id && b.progress?.dir === d);
  if (!saved.dir && !going(1) && going(-1)) {
    state.dir = -1;
    render();
  }
  setInterval(() => document.visibilityState === 'visible' && refresh(), REFRESH_MS);
  document.addEventListener('visibilitychange', () => document.visibilityState === 'visible' && refresh());
  try {
    await startMap();
  } catch (err) {
    console.error(err);
    notice('This phone can’t show the map. Arrival times still work.');
  }
}

let refreshing = false;
async function refresh() {
  if (refreshing) return;
  refreshing = true;
  try {
    const live = await api('/api/live');
    state.buses = live.buses;
    state.skew = live.now - Date.now() / 1000;
    state.loadedAt = live.now;
    if (state.failed) notice('');
    state.failed = false;
  } catch (err) {
    if (err.status === 401) return location.reload();
    state.failed = true;
    notice(state.loadedAt ? `${err.message} Showing buses from ${clock(state.loadedAt)}.` : err.message);
  } finally {
    refreshing = false;
  }
  render();
  drawBuses();
}

function notice(text) {
  $('notice').textContent = text;
  $('notice').hidden = !text;
}

/* Arrival times */

const wait = (seconds) => (seconds < 45 ? 'Due' : `${Math.max(1, Math.round(seconds / 60))} min`);

/** Buses heading for a stop in the chosen direction, soonest first. */
function arrivals(index) {
  const list = [];
  for (const bus of state.buses) {
    const p = bus.progress;
    if (bus.route_id !== state.route.id || !p || p.dir !== state.dir) continue;
    if (p.stop === index) list.push({ bus, order: -1, label: 'Here', note: p.waiting ? 'waiting to leave' : 'at the stop' });
    const eta = p.etas.find(([i]) => i === index);
    if (!eta) continue;
    if (p.waiting) list.push({ bus, order: 1e6 + eta[1], label: wait(eta[1]), note: 'after it leaves' });
    else list.push({ bus, order: eta[1] - now(), label: wait(eta[1] - now()), note: `about ${clock(eta[1])}` });
  }
  return list.sort((a, b) => a.order - b.order);
}

function routeView() {
  const onRoute = (d) => {
    const n = state.buses.filter((b) => b.route_id === route.id && b.progress?.dir === d).length;
    return n === 0 ? 'no buses' : n === 1 ? '1 bus' : `${n} buses`;
  };
  const { route, dir } = state;
  const { stops, at, length } = route;
  const ends = [stops.at(-1).name, stops[0].name];
  const head = h('div', { className: 'routehead' },
    state.routes.length > 1
      ? h('select', { 'aria-label': 'Route', onchange: (e) => chooseRoute(Number(e.target.value)) },
          state.routes.map((r) => h('option', { value: r.id, selected: r === route }, r.name)))
      : h('h2', {}, route.name),
    route.kind === 'two_way' && h('div', { className: 'segments', role: 'group', 'aria-label': 'Direction' },
      [1, -1].map((d, i) => h('button', { type: 'button', 'aria-pressed': String(dir === d), onclick: () => {
        state.dir = d;
        remember();
        render();
      } }, `To ${ends[i]}`, h('small', {}, onRoute(d))))));

  const order = stops.map((_, i) => i);
  if (dir === -1) order.reverse();
  const riding = state.buses.filter((b) => b.route_id === route.id && b.progress?.dir === dir);

  const items = order.map((i, n) => {
    const list = arrivals(i);
    const first = list[0];
    const next = order[n + 1];
    // Each bus is drawn part-way down the row it has reached, as it is part-way along the road.
    const from = at[i];
    const span = next === undefined ? (route.kind === 'loop' ? length - from : 0) : Math.abs(at[next] - from);
    const here = riding.filter(({ progress: p }) => {
      const past = (p.along - from) * dir;
      return (n === 0 && past < 0) || (past >= 0 && (past < span || next === undefined));
    });
    const chosen = state.stop === i;
    return h('li', { className: chosen ? 'chosen' : '' },
      h('button', { type: 'button', className: 'stop', 'aria-expanded': String(chosen), onclick: () => chooseStop(chosen ? null : i) },
        h('span', {}, stops[i].name),
        h('span', { className: 'when' }, first ? [h('b', {}, first.label), h('small', {}, `${first.bus.name}, ${first.note}`)] : h('small', {}, 'No bus on its way'))),
      chosen && list.length > 1 && h('ul', { className: 'arrivals' },
        list.slice(1).map((a) => h('li', {}, h('span', {}, a.bus.name), h('span', {}, h('b', {}, a.label), ` ${a.note}`)))),
      here.map((b) => h('span', {
        className: 'busdot', title: b.name,
        style: `top: ${span ? Math.min(100, Math.max(0, (((b.progress.along - from) * dir) / span) * 100)) : 0}%`,
      })));
  });
  return [head, h('ol', { className: 'line' }, items)];
}

const describe = (bus) => {
  const p = bus.progress;
  const route = state.routes.find((r) => r.id === bus.route_id);
  if (bus.status === 'offline') return `No signal since ${clock(bus.t)}`;
  if (p && p.stop !== null && route) return `At ${route.stops[p.stop]?.name}`;
  if (p && p.etas.length && route) return `Next stop ${route.stops[p.etas[0][0]]?.name}`;
  return { moving: `Moving at ${Math.round(bus.spd ?? 0)} km/h`, stopped: 'Stopped', parked: 'Parked' }[bus.status];
};

function render() {
  const body = $('sheet-body');
  const top = body.scrollTop;
  const focus = [...body.querySelectorAll('button, select')].indexOf(document.activeElement);
  if (document.activeElement?.tagName === 'SELECT' && body.contains(document.activeElement)) return; // a list may be open
  body.replaceChildren(
    ...(state.route ? routeView() : []),
    h('h2', { className: 'sub' }, 'All buses'),
    state.buses.length
      ? h('ul', { className: 'buses' }, state.buses.map((bus) =>
          h('li', {}, h('button', { type: 'button', onclick: () => showBus(bus) },
            h('span', {}, h('b', {}, bus.name), bus.public === false && ' (hidden from students)', h('small', {}, describe(bus))),
            h('small', {}, ago(now() - bus.t))))))
      : h('p', { className: 'empty' }, state.loadedAt ? 'No buses are reporting yet.' : 'Looking for buses…'));
  body.scrollTop = top;
  if (focus >= 0) body.querySelectorAll('button, select')[focus]?.focus({ preventScroll: true });
}

function chooseRoute(id) {
  document.activeElement?.blur();
  state.route = state.routes.find((r) => r.id === id);
  state.dir = 1;
  state.stop = null;
  remember();
  render();
  drawRoute(true);
}

function chooseStop(i) {
  state.stop = i;
  remember();
  render();
  drawRoute(false);
  if (i !== null) {
    const s = state.route.stops[i];
    view?.map.easeTo({ center: [s.lon, s.lat], zoom: Math.max(view.map.getZoom(), 14) });
  }
}

function showBus(bus) {
  view?.map.easeTo({ center: [bus.lon, bus.lat], zoom: Math.max(view.map.getZoom(), 15) });
}

/* The map */

async function startMap() {
  const { createMap, lines, points, routeLine, fit } = await import('./map.js');
  const wide = matchMedia('(min-width: 800px)');
  const padding = () => (wide.matches ? { left: 400, top: 60, right: 0, bottom: 0 } : { left: 0, top: 60, right: 0, bottom: innerHeight * 0.52 });
  const made = await createMap($('map'), { padding: padding() });
  view = { ...made, lines, points, routeLine, fit };
  wide.addEventListener('change', () => view.map.setPadding(padding()));
  view.map.addControl(new view.maplibregl.GeolocateControl({ positionOptions: { enableHighAccuracy: true }, trackUserLocation: true }), 'top-right');
  document.querySelector('.maplibregl-ctrl-top-right').style.top = '62px';
  document.querySelector('.maplibregl-ctrl-top-left').style.top = '62px';
  if (!view.hasStreets) notice('The street map didn’t load. Buses and stops still show.');
  view.map.on('click', 'stops', (e) => chooseStop(e.features[0].properties.i));
  drawRoute(true);
  drawBuses();
}

function drawRoute(move) {
  if (!view) return;
  const { map, lines, points, routeLine, fit } = view;
  const { route } = state;
  map.getSource('line').setData(lines(route ? [routeLine(route)] : []));
  map.getSource('stops').setData(points(route?.stops ?? [], state.stop));
  if (move) fit(map, route ? routeLine(route) : state.buses.map((b) => [b.lat, b.lon]), false);
}

function drawBuses() {
  if (!view) return;
  const seen = new Set();
  for (const bus of state.buses) {
    seen.add(bus.id);
    let m = markers.get(bus.id);
    if (!m) {
      const label = h('span');
      const el = h('div', { className: 'pin' }, h('i'), label);
      m = { el, label, marker: new view.maplibregl.Marker({ element: el, anchor: 'top', offset: [0, -17] }).setLngLat([bus.lon, bus.lat]).addTo(view.map) };
      el.addEventListener('click', () => showBus(m.bus));
      markers.set(bus.id, m);
    }
    m.bus = bus;
    m.label.textContent = bus.name;
    m.el.classList.toggle('offline', bus.status === 'offline');
    m.el.classList.toggle('still', bus.status !== 'moving' || bus.hdg === null);
    m.el.style.setProperty('--heading', `${bus.hdg ?? 0}deg`);
    glide(m, [bus.lon, bus.lat]);
  }
  for (const [id, m] of markers) {
    if (seen.has(id)) continue;
    m.marker.remove();
    markers.delete(id);
  }
}

/** Slides a marker to its new place, so the eye can follow it. */
function glide(m, to) {
  cancelAnimationFrame(m.frame);
  const { lng, lat } = m.marker.getLngLat();
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) return m.marker.setLngLat(to);
  const began = performance.now();
  const move = (t) => {
    const f = Math.min(1, Math.max(0, (t - began) / 900));
    m.marker.setLngLat([lng + (to[0] - lng) * f, lat + (to[1] - lat) * f]);
    if (f < 1) m.frame = requestAnimationFrame(move);
  };
  m.frame = requestAnimationFrame(move);
}

/* Account */

function showAccount() {
  const { me } = state;
  const dialog = openDialog(me.name || 'Your account',
    h('p', {}, me.email, h('br'), h('span', { className: 'hint' }, me.role === 'manager' ? 'Manager account' : 'Student account')),
    me.role === 'manager' && h('a', { className: 'button', href: '/manage' }, 'Open manager pages'),
    h('button', { className: 'plain', onclick: async () => {
      await api('/auth/signout', {});
      location.href = '/';
    } }, 'Sign out'),
    h('div', { className: 'row' },
      h('a', { href: '/privacy' }, 'Privacy notice'),
      h('button', { className: 'link', onclick: () => {
        dialog.close();
        formDialog('Delete your account?', h('p', {}, 'Your name and email address are removed from BusLink straight away. You can sign up again later.'), 'Delete my account', async () => {
          await api('/auth/delete-account', {});
          location.href = '/';
        }, true);
      } }, 'Delete my account')),
    h('button', { className: 'plain', onclick: () => dialog.close() }, 'Close'));
}

let me = null;
try {
  me = await api('/api/me');
} catch (err) {
  await showSignIn();
  if (err.status !== 401) {
    $('problem').textContent = err.message;
    $('problem').hidden = false;
  }
}
if (me) {
  start(me).catch((err) => {
    console.error(err);
    notice(err.message);
  });
}
