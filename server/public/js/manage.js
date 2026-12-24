import { ago, api, clock, field, formDialog, h, openDialog, options } from './ui.js';

const page = document.getElementById('page');
const M = '/api/manage';
const now = () => Date.now() / 1000;
const today = () => new Date(Date.now() + 3600e3).toISOString().slice(0, 10); // Lagos is UTC+1

const head = (title, ...actions) => h('div', { className: 'head' }, h('h1', {}, title), actions);
const empty = (text) => h('p', { className: 'empty' }, text);
const idOrNull = (v) => (v === '' ? null : Number(v));

/* ---------- Buses ---------- */

async function buses() {
  const [list, routes] = await Promise.all([api(`${M}/vehicles`), api('/api/routes')]);
  const routeName = (id) => routes.find((r) => r.id === id)?.name ?? 'No route, so no arrival times';
  const edit = (v) => {
    const name = h('input', { name: 'name', value: v?.name ?? '', required: true, maxLength: 40 });
    const plate = h('input', { name: 'plate', value: v?.plate ?? '', maxLength: 20 });
    const route = h('select', { name: 'route' }, options([[null, 'No route'], ...routes.map((r) => [r.id, r.name])], v?.route_id ?? null));
    const shown = h('input', { type: 'checkbox', name: 'shown', checked: Boolean(v?.public) });
    formDialog(v ? `Edit ${v.name}` : 'Add a bus', [
      field('Name', name, 'What students will see, such as Bus 01.'),
      field('Number plate (optional)', plate),
      field('Route', route),
      h('label', { className: 'check' }, shown, 'Show this bus to students'),
    ], 'Save', async () => {
      const body = { name: name.value, plate: plate.value, route_id: idOrNull(route.value), public: shown.checked };
      await (v ? api(`${M}/vehicles/${v.id}`, body, 'PUT') : api(`${M}/vehicles`, body));
      show();
    });
  };
  return [
    head('Buses', h('button', { onclick: () => edit() }, 'Add a bus')),
    list.length
      ? h('ul', { className: 'items' }, list.map((v) => h('li', {},
          h('div', {}, h('b', {}, v.name), v.plate && ` ${v.plate}`,
            h('small', {}, routeName(v.route_id)),
            h('small', {}, v.device_id ? `Tracker ${v.device_id}, ${v.t ? `last report ${ago(now() - v.t)}` : 'no reports yet'}` : 'No tracker fitted'),
            h('small', { className: v.public ? 'good' : 'wait' }, v.public ? 'Shown to students' : 'Hidden from students')),
          h('button', { className: 'plain', 'aria-label': `Edit ${v.name}`, onclick: () => edit(v) }, 'Edit'))))
      : empty('No buses yet. Add the first one, then set up a tracker for it.'),
  ];
}

/* ---------- Trackers ---------- */

function copyRow(label, value) {
  const button = h('button', { type: 'button', className: 'plain', 'aria-label': `Copy ${label}`, onclick: async () => {
    await navigator.clipboard.writeText(value);
    button.textContent = 'Copied';
  } }, 'Copy');
  return h('div', { className: 'copy' }, h('code', {}, value), button);
}

function showSetup(s) {
  const dialog = openDialog(`Set up ${s.id}`,
    h('p', { className: 'hint' }, 'These are shown only once. The setup code works for 24 hours.'),
    h('ol', { className: 'steps' },
      h('li', {}, 'In EMQX, open Access Control, then Authentication, and add this username and password. If the username is already there, delete it first.',
        copyRow('username', s.username), copyRow('password', s.password)),
      h('li', {}, 'Power up the tracker, join its WiFi network from your phone, and enter this ID and setup code.',
        copyRow('tracker ID', s.id), copyRow('setup code', s.code)),
      h('li', {}, 'Wait for the tracker’s page to confirm signal, GPS and server. It then shows as online here.')),
    h('button', { onclick: () => dialog.close() }, 'Done'));
  dialog.addEventListener('close', show);
}

async function trackers() {
  const [list, vehicles] = await Promise.all([api(`${M}/devices`), api(`${M}/vehicles`)]);
  const busSelect = (own) => h('select', {}, options(
    [[null, 'Not on a bus yet'], ...vehicles.filter((v) => !v.device_id || v.id === own).map((v) => [v.id, v.name])], own ?? null));

  const add = () => {
    const id = h('input', { required: true, maxLength: 20, autocapitalize: 'characters', value: `BL-${String(list.length + 1).padStart(3, '0')}` });
    const bus = busSelect();
    formDialog('Add a tracker', [field('Tracker ID', id, 'Write the same ID on the unit’s label.'), field('Bus', bus)], 'Get setup code', async () => {
      showSetup(await api(`${M}/devices`, { id: id.value, vehicle_id: idOrNull(bus.value) }));
    });
  };
  const settings = (d) => {
    const bus = busSelect(d.vehicle_id);
    const number = (value, min, max) => h('input', { type: 'number', value, min, max, required: true });
    const move = number(d.move_s, 5, 300);
    const park = number(d.park_s, 30, 3600);
    const batch = number(d.batch, 1, 10);
    const f = d.fw_update ?? {};
    const fw = {
      ver: h('input', { value: f.ver ?? '' }), url: h('input', { type: 'url', value: f.url ?? '' }),
      size: h('input', { type: 'number', min: 1, value: f.size ?? '' }), sha256: h('input', { value: f.sha256 ?? '' }), sig: h('input', { value: f.sig ?? '' }),
    };
    formDialog(`Settings for ${d.id}`, [
      field('Bus', bus),
      field('Seconds between positions while moving', move),
      field('Seconds between positions while parked', park),
      field('Positions sent together while moving', batch, 'Two halves the number of messages, and keeps EMQX inside its free limit.'),
      h('details', { open: Boolean(d.fw_update) }, h('summary', {}, 'Firmware update'), h('div', { className: 'stack' },
        h('p', { className: 'hint' }, 'Leave the version empty for no update. Try an update on one tracker before the rest.'),
        field('Version', fw.ver), field('Download address', fw.url), field('File size in bytes', fw.size), field('SHA-256', fw.sha256), field('Signature', fw.sig))),
    ], 'Save', async () => {
      const update = fw.ver.value.trim()
        ? { ver: fw.ver.value, url: fw.url.value, size: Number(fw.size.value), sha256: fw.sha256.value, sig: fw.sig.value } : null;
      const { sent } = await api(`${M}/devices/${d.id}`, {
        vehicle_id: idOrNull(bus.value), move_s: Number(move.value), park_s: Number(park.value), batch: Number(batch.value), fw_update: update,
      }, 'PUT');
      show();
      if (!sent) {
        const note = openDialog('Saved, but not sent', h('p', {}, 'The settings are saved here, but EMQX didn’t accept them, so the tracker hasn’t been told. Check the EMQX keys, then save again.'),
          h('button', { onclick: () => note.close() }, 'OK'));
      }
    });
  };
  const newCode = (d) => formDialog(`New setup code for ${d.id}?`,
    h('p', {}, 'The unit using this ID now stops working until it is set up again. Use this for a replaced or reset unit.'),
    'Get setup code', async () => showSetup(await api(`${M}/devices/${d.id}/setup`, {})), true);
  const block = (d) => formDialog(d.blocked ? `Unblock ${d.id}?` : `Block ${d.id}?`,
    h('p', {}, d.blocked ? 'Its reports will be accepted again.' : 'Its reports are refused from now on. For a stolen unit, also delete its username in EMQX.'),
    d.blocked ? 'Unblock' : 'Block', async () => {
      await api(`${M}/devices/${d.id}/block`, { blocked: !d.blocked });
      show();
    }, !d.blocked);
  const status = (d) => {
    if (d.blocked) return ['bad', 'Blocked'];
    if (!d.registered_at) return ['wait', d.setup_expires > now() ? 'Waiting to be set up' : 'Setup code expired'];
    if (!d.seen_at) return ['wait', 'Set up, no reports yet'];
    return now() - d.seen_at < 180 && d.online !== 0 ? ['good', 'Online'] : ['bad', `Offline, last heard ${ago(now() - d.seen_at)}`];
  };
  return [
    head('Trackers', h('button', { onclick: add }, 'Add a tracker')),
    list.length
      ? h('ul', { className: 'items' }, list.map((d) => {
          const [tone, label] = status(d);
          const facts = [d.fw && `firmware ${d.fw}`, d.sat !== null && `${d.sat} satellites`, d.sig !== null && `signal ${d.sig} of 31`].filter(Boolean).join(', ');
          return h('li', {},
            h('div', {}, h('b', {}, d.id), h('small', {}, d.vehicle ? `On ${d.vehicle}` : 'Not on a bus'), h('small', { className: tone }, label),
              d.bat === 1 && h('small', { className: 'bad' }, 'Running on its backup battery'), facts && h('small', {}, facts)),
            h('div', { className: 'row end' },
              h('button', { className: 'plain', onclick: () => settings(d) }, 'Settings'),
              h('button', { className: 'plain', onclick: () => newCode(d) }, 'New setup code'),
              h('button', { className: d.blocked ? 'plain' : 'danger', onclick: () => block(d) }, d.blocked ? 'Unblock' : 'Block')));
        }))
      : empty('No trackers yet. Adding one gives you a setup code for the unit.'),
  ];
}

/* ---------- Routes ---------- */

const KINDS = [['two_way', 'Up and down the same road'], ['loop', 'Round in a loop'], ['one_way', 'One way only']];

async function routes() {
  const list = await api('/api/routes');
  return [
    head('Routes', h('button', { onclick: () => editRoute() }, 'Add a route')),
    list.length
      ? h('ul', { className: 'items' }, list.map((r) => h('li', {},
          h('div', {}, h('b', {}, r.name), h('small', {}, `${r.stops.length} stops, ${(r.length / 1000).toFixed(1)} km`),
            h('small', {}, r.path.length >= 2 ? 'Follows the drawn road line' : 'Straight lines between stops')),
          h('button', { className: 'plain', 'aria-label': `Edit ${r.name}`, onclick: () => editRoute(r) }, 'Edit'))))
      : empty('No routes yet. Buses still show on the map without one, but have no arrival times.'),
  ];
}

async function editRoute(route) {
  const stops = structuredClone(route?.stops ?? []);
  const path = structuredClone(route?.path ?? []);
  let mode = 'stops';
  let view = null;
  let pins = [];
  const name = h('input', { value: route?.name ?? '', maxLength: 60 });
  const kind = h('select', {}, options(KINDS, route?.kind ?? 'two_way'));
  const listBox = h('div');
  const tools = h('div', { className: 'stack' });
  const problem = h('p', { className: 'problem', role: 'alert', hidden: true });
  const pane = h('div', { className: 'pane', role: 'region', 'aria-label': 'Route map' });

  const draw = () => {
    tools.replaceChildren(
      h('div', { className: 'segments', role: 'group', 'aria-label': 'What tapping the map adds' },
        [['stops', 'Add stops'], ['line', 'Draw the road']].map(([m, label]) =>
          h('button', { type: 'button', 'aria-pressed': String(mode === m), onclick: () => { mode = m; draw(); } }, label))),
      h('p', { className: 'hint' }, mode === 'stops'
        ? 'Tap the map to add the next stop. Drag a number to move it.'
        : 'Tap along the road from the first stop to the last. Without a line, buses are measured against straight lines between stops.'),
      h('div', { className: 'row', hidden: mode !== 'line' },
        h('button', { type: 'button', className: 'plain', disabled: !path.length, onclick: () => { path.pop(); draw(); } }, 'Undo last point'),
        h('button', { type: 'button', className: 'plain', disabled: !path.length, onclick: () => { path.length = 0; draw(); } }, 'Clear line')));
    const swap = (i, j) => { [stops[i], stops[j]] = [stops[j], stops[i]]; draw(); };
    listBox.replaceChildren(stops.length
      ? h('ol', { className: 'editstops' }, stops.map((s, i) => h('li', {},
          h('b', {}, String(i + 1)),
          h('input', { value: s.name, maxLength: 60, placeholder: 'Stop name', 'aria-label': `Name of stop ${i + 1}`, oninput: (e) => { s.name = e.target.value; } }),
          h('button', { type: 'button', className: 'plain', 'aria-label': `Move stop ${i + 1} up`, disabled: i === 0, onclick: () => swap(i, i - 1) }, '↑'),
          h('button', { type: 'button', className: 'plain', 'aria-label': `Move stop ${i + 1} down`, disabled: i === stops.length - 1, onclick: () => swap(i, i + 1) }, '↓'),
          h('button', { type: 'button', className: 'danger', 'aria-label': `Remove stop ${i + 1}`, onclick: () => { stops.splice(i, 1); draw(); } }, '×'))))
      : empty('No stops yet.'));
    drawMap();
  };
  const drawLine = () => view.map.getSource('line').setData(view.lines([view.routeLine({ stops, path, kind: kind.value })]));
  const drawMap = () => {
    if (!view) return;
    drawLine();
    pins.forEach((p) => p.remove());
    const pin = (className, text, lat, lon, moved) => {
      const marker = new view.maplibregl.Marker({ element: h('div', { className }, text), draggable: true }).setLngLat([lon, lat]).addTo(view.map);
      marker.on('drag', () => { const at = marker.getLngLat(); moved(at.lat, at.lng); drawLine(); });
      return marker;
    };
    pins = [
      ...(mode === 'line' ? path.map((p) => pin('linept', '', p[0], p[1], (lat, lon) => { p[0] = lat; p[1] = lon; })) : []),
      ...stops.map((s, i) => pin('stopnum', String(i + 1), s.lat, s.lon, (lat, lon) => { s.lat = lat; s.lon = lon; })),
    ];
  };
  kind.onchange = drawMap;

  const save = h('button', { onclick: async () => {
    problem.hidden = true;
    save.disabled = true;
    try {
      const body = { name: name.value, kind: kind.value, stops, path: path.length >= 2 ? path : [] };
      await (route ? api(`${M}/routes/${route.id}`, body, 'PUT') : api(`${M}/routes`, body));
      show();
    } catch (err) {
      problem.textContent = err.message;
      problem.hidden = false;
      problem.scrollIntoView({ block: 'nearest' });
    }
    save.disabled = false;
  } }, 'Save route');
  page.replaceChildren(
    head(route ? `Edit ${route.name}` : 'Add a route'),
    h('div', { className: 'split' },
      h('div', { className: 'stack' }, field('Name', name), field('How buses run it', kind), tools, listBox, problem,
        h('div', { className: 'row' }, save, h('button', { className: 'plain', onclick: show }, 'Cancel'),
          route && h('button', { className: 'danger', onclick: () => formDialog(`Delete ${route.name}?`, h('p', {}, 'Its buses stay on the map but lose their arrival times.'), 'Delete route', async () => {
            await api(`${M}/routes/${route.id}`, undefined, 'DELETE');
            show();
          }, true) }, 'Delete route'))),
      pane));
  draw();
  view = await openMap(pane);
  if (!view) return;
  view.map.on('click', (e) => {
    const { lat, lng } = e.lngLat;
    if (mode === 'stops') stops.push({ name: '', lat, lon: lng });
    else path.push([lat, lng]);
    draw();
    if (mode === 'stops') listBox.querySelector('li:last-child input').focus({ preventScroll: true });
  });
  if (stops.length) view.fit(view.map, view.routeLine({ stops, path, kind: kind.value }), false);
  drawMap();
}

async function openMap(pane) {
  try {
    const mod = await import('./map.js');
    return { ...mod, ...(await mod.createMap(pane)) };
  } catch (err) {
    console.error(err);
    pane.replaceChildren(h('p', { className: 'empty', style: 'padding: 16px' }, 'The map couldn’t start on this device.'));
    return null;
  }
}

/* ---------- Trips ---------- */

async function trips() {
  const vehicles = await api(`${M}/vehicles`);
  if (!vehicles.length) return [head('Trips'), empty('Add a bus first. Its trips appear here once its tracker reports.')];
  const bus = h('select', {}, options(vehicles.map((v) => [v.id, v.name]), vehicles[0].id));
  const day = h('input', { type: 'date', value: today(), max: today() });
  const results = h('div');
  const pane = h('div', { className: 'pane', role: 'region', 'aria-label': 'Trip map' });
  let view = null;
  let current = [];

  const pick = (trip) => {
    results.querySelectorAll('.trip').forEach((b, i) => b.setAttribute('aria-pressed', String(current[i] === trip)));
    if (!view) return;
    const line = trip ? trip.points.map(([, lat, lon]) => [lat, lon]) : [];
    view.map.getSource('line').setData(view.lines([line]));
    view.map.getSource('stops').setData(view.points(trip ? [line[0], line.at(-1)].map(([lat, lon]) => ({ lat, lon })) : [], 1));
    view.fit(view.map, line);
  };
  let asked = 0;
  const load = async () => {
    const mine = ++asked;
    results.replaceChildren(empty('Loading trips…'));
    try {
      const got = await api(`${M}/trips?vehicle=${bus.value}&day=${day.value}`);
      if (mine !== asked) return; // a newer choice is on its way
      current = got.trips;
      const km = current.reduce((sum, t) => sum + t.km, 0);
      results.replaceChildren(...(current.length ? [
        h('p', { className: 'hint' }, `${current.length} ${current.length === 1 ? 'trip' : 'trips'}, ${km.toFixed(1)} km`),
        h('ul', { className: 'items' }, current.map((t) => h('li', {}, h('button', { type: 'button', className: 'trip', onclick: () => pick(t) },
          h('span', {}, h('b', {}, `${clock(t.start)} to ${clock(t.end)}`), h('small', {}, `${t.from ?? 'Away from stops'} to ${t.to ?? 'away from stops'}`)),
          h('span', { style: 'text-align: right' }, `${t.km} km`, h('small', {}, `top speed ${t.max_kmh} km/h`)))))),
      ] : [empty(got.readings ? 'The bus reported, but didn’t go anywhere.' : 'No reports from this bus on this day.')]));
      pick(current[0]);
    } catch (err) {
      if (mine === asked) results.replaceChildren(h('p', { className: 'problem' }, err.message));
    }
  };
  bus.onchange = load;
  day.onchange = load;
  openMap(pane).then((v) => {
    view = v;
    pick(current[0]);
  });
  load();
  return [head('Trips'), h('div', { className: 'split' }, h('div', { className: 'stack' }, field('Bus', bus), field('Day', day), results), pane)];
}

/* ---------- Managers ---------- */

async function managers() {
  const list = await api(`${M}/managers`);
  const add = () => {
    const email = h('input', { type: 'email', required: true });
    formDialog('Add a manager', field('Email address', email, 'They become a manager when they next sign in with this address. BusLink doesn’t email them.'), 'Add', async () => {
      await api(`${M}/managers`, { email: email.value });
      show();
    });
  };
  const remove = (m) => formDialog(`Remove ${m.email}?`, h('p', {}, 'They keep a student account and lose these pages at once.'), 'Remove', async () => {
    await api(`${M}/managers/${encodeURIComponent(m.email)}`, undefined, 'DELETE');
    show();
  }, true);
  return [
    head('Managers', h('button', { onclick: add }, 'Add a manager')),
    h('ul', { className: 'items' }, list.map((m) => h('li', {},
      h('div', {}, h('b', {}, m.name || m.email), m.name && h('small', {}, m.email), h('small', {}, m.owner ? 'Owner' : m.joined ? 'Manager' : 'Not signed in yet')),
      !m.owner && h('button', { className: 'danger', onclick: () => remove(m) }, 'Remove')))),
  ];
}

/* ---------- Moving between pages ---------- */

const PAGES = { buses, routes, trackers, trips, managers };

async function show() {
  const name = PAGES[location.hash.slice(1)] ? location.hash.slice(1) : 'buses';
  document.querySelectorAll('#tabs a').forEach((a) => {
    if (a.hash === `#${name}`) a.setAttribute('aria-current', 'page');
    else a.removeAttribute('aria-current');
  });
  try {
    const content = await PAGES[name]();
    page.replaceChildren(...content);
  } catch (err) {
    if (err.status === 401 || err.status === 403) return location.replace('/');
    page.replaceChildren(h('p', { className: 'problem' }, err.message), h('div', {}, h('button', { onclick: show }, 'Try again')));
  }
}
addEventListener('hashchange', show);
show();
