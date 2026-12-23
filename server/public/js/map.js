import * as maplibregl from '/vendor/maplibre-gl.mjs';

maplibregl.setWorkerUrl('/vendor/maplibre-gl-worker.mjs');

const STYLE = 'https://tiles.openfreemap.org/styles/positron';
const KANO = [8.5, 11.99];

/** Loads the background map, or a plain one when it can't be reached: buses matter more than streets. */
async function loadStyle() {
  try {
    const res = await fetch(STYLE, { signal: AbortSignal.timeout(10000) });
    if (res.ok) return [await res.json(), true];
  } catch {}
  return [{ version: 8, sources: {}, layers: [{ id: 'plain', type: 'background', paint: { 'background-color': '#e8edf0' } }] }, false];
}

export async function createMap(container, { padding } = {}) {
  if (!document.querySelector('link[href="/vendor/maplibre-gl.css"]')) {
    const css = Object.assign(document.createElement('link'), { rel: 'stylesheet', href: '/vendor/maplibre-gl.css' });
    document.head.prepend(css);
  }
  const [style, hasStreets] = await loadStyle();
  const map = new maplibregl.Map({
    container, style, center: KANO, zoom: 12, minZoom: 8,
    attributionControl: false, dragRotate: false, pitchWithRotate: false,
  });
  map.touchZoomRotate.disableRotation();
  map.addControl(new maplibregl.AttributionControl({ compact: true }), 'top-left');
  if (padding) map.setPadding(padding);
  await map.once('load');
  map.addSource('line', { type: 'geojson', data: lines([]) });
  map.addLayer({
    id: 'line', type: 'line', source: 'line', layout: { 'line-cap': 'round', 'line-join': 'round' },
    paint: { 'line-color': '#3a85c6', 'line-width': 5, 'line-opacity': 0.75 },
  });
  map.addSource('stops', { type: 'geojson', data: points([]) });
  map.addLayer({
    id: 'stops', type: 'circle', source: 'stops',
    paint: { 'circle-radius': ['case', ['get', 'chosen'], 9, 6], 'circle-color': ['case', ['get', 'chosen'], '#1d5f97', '#fff'], 'circle-stroke-color': '#1d5f97', 'circle-stroke-width': 3 },
  });
  return { map, hasStreets, maplibregl };
}

/** `list` holds lines of [lat, lon]. */
export const lines = (list) => ({
  type: 'Feature', properties: {},
  geometry: { type: 'MultiLineString', coordinates: list.map((l) => l.map(([lat, lon]) => [lon, lat])) },
});

export const points = (stops, chosen) => ({
  type: 'FeatureCollection',
  features: stops.map((s, i) => ({ type: 'Feature', properties: { i, chosen: i === chosen }, geometry: { type: 'Point', coordinates: [s.lon, s.lat] } })),
});

export function routeLine(route) {
  const line = route.path.length >= 2 ? route.path : route.stops.map((s) => [s.lat, s.lon]);
  return route.kind === 'loop' && line.length ? [...line, line[0]] : line;
}

/** Fits the view to a list of [lat, lon]. */
export function fit(map, list, animate = true) {
  if (!list.length) return;
  const lat = list.map((p) => p[0]);
  const lon = list.map((p) => p[1]);
  const options = { padding: 40, maxZoom: 15, animate };
  map.fitBounds([[Math.min(...lon), Math.min(...lat)], [Math.max(...lon), Math.max(...lat)]], options);
}
