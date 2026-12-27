'use strict';
let hubAccess = '';
let hubRefresh = null;
let hubSession = '';
let hubSequence = 0;
let hubDevicesAfter = '';
let hubSessionsAfter = '';
const hubElement = id => document.getElementById(id);
function hubStatus(message) { hubElement('hub-status').textContent = message; }
async function hubRefreshAccess() {
  if (hubRefresh) return hubRefresh;
  const refresh = async () => {
    const response = await fetch('/auth/refresh', {method: 'POST', credentials: 'same-origin', headers: {'Content-Type': 'application/json'}, body: '{}'});
    if (!response.ok) throw new Error('Sign in to Athena to view AgentHub.');
    hubAccess = (await response.json()).access_token;
  };
  hubRefresh = (navigator.locks ? navigator.locks.request('athena-session', refresh) : refresh()).finally(() => { hubRefresh = null; });
  return hubRefresh;
}
async function hubRequest(path, method = 'GET', retry = true) {
  if (!hubAccess) await hubRefreshAccess();
  const response = await fetch(path, {method, credentials: 'same-origin', headers: {Authorization: `Bearer ${hubAccess}`}});
  if (response.status === 401 && retry) {
    await hubRefreshAccess();
    return hubRequest(path, method, false);
  }
  if (!response.ok) throw new Error(response.status === 503 ? 'AgentHub is unavailable. Try again later.' : `Request failed (${response.status}).`);
  return response.status === 204 ? null : response.json();
}
function hubButton(label, action) {
  const button = document.createElement('button');
  button.type = 'button'; button.textContent = label;
  button.addEventListener('click', () => hubRun(action));
  return button;
}
async function hubRun(action) {
  try { await action(); hubStatus(''); }
  catch (error) { hubStatus(error.message); }
}
async function hubLoadDevices(reset = false) {
  const page = await hubRequest(`/api/v1/devices${reset || !hubDevicesAfter ? '' : '?after=' + encodeURIComponent(hubDevicesAfter)}`);
  if (reset) hubElement('hub-devices').replaceChildren();
  for (const device of page.items) {
    const item = document.createElement('li');
    const title = document.createElement('span');
    title.textContent = `${device.name} · ${device.platform} · ${device.revoked ? 'Revoked' : 'Registered'}`;
    item.append(title);
    if (!device.revoked) item.append(hubButton('Revoke', async () => {
      if (!window.confirm(`Revoke access for ${device.name}?`)) return;
      await hubRequest('/api/v1/devices/' + encodeURIComponent(device.id), 'DELETE');
      await hubLoadDevices(true);
    }));
    hubElement('hub-devices').append(item);
  }
  hubDevicesAfter = page.next_after;
  hubElement('hub-more-devices').hidden = !hubDevicesAfter;
}
async function hubLoadSessions(reset = false) {
  const page = await hubRequest(`/api/v1/sessions${reset || !hubSessionsAfter ? '' : '?after=' + encodeURIComponent(hubSessionsAfter)}`);
  if (reset) hubElement('hub-sessions').replaceChildren();
  for (const session of page.items) {
    const item = document.createElement('li');
    item.append(hubButton(`${session.title} · ${session.provider} · ${session.last_sequence} events`, async () => {
      hubSession = session.id; hubSequence = 0;
      hubElement('hub-history-title').textContent = session.title;
      hubElement('hub-events').replaceChildren();
      await hubLoadEvents();
    }));
    hubElement('hub-sessions').append(item);
  }
  hubSessionsAfter = page.next_after;
  hubElement('hub-more-sessions').hidden = !hubSessionsAfter;
}
async function hubLoadEvents() {
  if (!hubSession) return;
  const session = hubSession;
  const after = hubSequence;
  const page = await hubRequest(`/api/v1/sessions/${encodeURIComponent(session)}/events?after=${hubSequence}`);
  if (session !== hubSession || after !== hubSequence) return;
  for (const event of page.items) {
    const item = document.createElement('li');
    const heading = document.createElement('strong');
    heading.textContent = `${event.sequence} · ${event.kind}`;
    const content = document.createElement('pre');
    content.textContent = JSON.stringify(event.payload, null, 2);
    item.append(heading, content); hubElement('hub-events').append(item);
  }
  hubSequence = page.next_after;
  hubElement('hub-more-events').hidden = page.items.length < 50;
}
async function hubReload() {
  await hubLoadDevices(true); await hubLoadSessions(true);
  await hubLoadEvents();
  hubElement('hub-content').hidden = false;
}
hubElement('hub-reload').addEventListener('click', () => hubRun(hubReload));
hubElement('hub-more-devices').addEventListener('click', () => hubRun(() => hubLoadDevices()));
hubElement('hub-more-sessions').addEventListener('click', () => hubRun(() => hubLoadSessions()));
hubElement('hub-more-events').addEventListener('click', () => hubRun(hubLoadEvents));
hubRun(async () => {
  try { await hubReload(); }
  catch (error) { hubElement('hub-login').hidden = false; throw error; }
});
