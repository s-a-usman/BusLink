/** Builds an element. Text is always set as text, so names can't inject markup. */
export function h(tag, props = {}, ...children) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (v === undefined || v === null) continue;
    if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
    else if (k in el && !k.startsWith('aria') && k !== 'style' && k !== 'list') el[k] = v;
    else el.setAttribute(k, v);
  }
  el.append(...children.flat().filter((c) => c !== null && c !== undefined && c !== false));
  return el;
}

export class ApiError extends Error {
  constructor(message, status) {
    super(message);
    this.status = status;
  }
}

export async function api(path, body, method = body === undefined ? 'GET' : 'POST') {
  let res;
  try {
    res = await fetch(path, {
      method,
      headers: body === undefined ? {} : { 'content-type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
      signal: AbortSignal.timeout(20000),
    });
  } catch {
    throw new ApiError('No connection. Check your internet and try again.', 0);
  }
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new ApiError(data.error ?? 'Something went wrong. Try again.', res.status);
  return data;
}

export const clock = (t) => new Date(t * 1000).toLocaleTimeString('en-GB', { hour: '2-digit', minute: '2-digit', timeZone: 'Africa/Lagos' });

export function ago(seconds) {
  if (seconds < 5) return 'just now';
  if (seconds < 60) return `${Math.floor(seconds)} s ago`;
  if (seconds < 3600) return `${Math.floor(seconds / 60)} min ago`;
  if (seconds < 86400) return `${Math.floor(seconds / 3600)} h ago`;
  return `${Math.floor(seconds / 86400)} days ago`;
}

/** Shows a dialog and removes it once closed. */
export function openDialog(title, ...content) {
  const id = `d${Math.random().toString(36).slice(2)}`;
  const dialog = h('dialog', { 'aria-labelledby': id }, h('div', { className: 'stack' }, h('h2', { id }, title), content));
  dialog.addEventListener('close', () => dialog.remove());
  document.body.append(dialog);
  dialog.showModal();
  return dialog;
}

/** A form in a dialog. `save` gets the form's values; a thrown error is shown in place. */
export function formDialog(title, fields, saveLabel, save, danger = false) {
  const problem = h('p', { className: 'problem', role: 'alert', hidden: true });
  const submit = h('button', { className: danger ? 'danger' : '' }, saveLabel);
  const form = h('form', { className: 'stack', onsubmit: async (e) => {
    e.preventDefault();
    submit.disabled = true;
    problem.hidden = true;
    try {
      await save(form.elements);
      dialog.close();
    } catch (err) {
      problem.textContent = err.message;
      problem.hidden = false;
    }
    submit.disabled = false;
  } }, fields, problem, h('div', { className: 'row end' },
    h('button', { type: 'button', className: 'plain', onclick: () => dialog.close() }, 'Cancel'), submit));
  const dialog = openDialog(title, form);
  return dialog;
}

export function field(label, control, hint) {
  control.id ||= `f${Math.random().toString(36).slice(2)}`;
  return h('div', {}, h('label', { htmlFor: control.id }, label), hint && h('p', { className: 'hint' }, hint), control);
}

export const options = (items, chosen) => items.map(([value, label]) => h('option', { value: value ?? '', selected: value === chosen }, label));
