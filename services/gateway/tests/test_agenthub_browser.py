from pathlib import Path
import shutil
import subprocess

import pytest


def test_agenthub_history_uses_text_and_resumes_cursor():
    node = shutil.which('node')
    if not node:
        pytest.skip('requires Node.js')
    script = r'''
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
class Element {
  constructor() { this.children = []; this.handlers = {}; this.hidden = true; this.textContent = ''; }
  append(...nodes) { this.children.push(...nodes); }
  replaceChildren(...nodes) { this.children = nodes; }
  addEventListener(type, callback) { this.handlers[type] = callback; }
  set innerHTML(_) { throw new Error('untrusted HTML insertion'); }
}
const elements = new Map();
const get = id => { if (!elements.has(id)) elements.set(id, new Element()); return elements.get(id); };
let refreshes = 0;
let holdUnauthorized = false, releaseUnauthorized;
const requests = [];
const hostile = '<img src=x onerror=alert(1)>';
async function fetch(path, options) {
  requests.push(path);
  if (holdUnauthorized && path !== '/auth/refresh') return new Promise(resolve => { releaseUnauthorized = () => resolve({ok: false, status: 401}); });
  let json;
  if (path === '/auth/refresh') {
    ++refreshes;
    assert.equal(options.credentials, 'same-origin');
    json = {access_token: 'access-test', user: {id: refreshes > 1 ? 'other-owner' : 'owner'}};
  } else {
    assert.equal(options.headers.Authorization, 'Bearer access-test');
    if (path === '/api/v1/devices') json = {items: [{id: 'device', name: hostile, platform: 'linux', revoked: false}], next_after: ''};
    else if (path === '/api/v1/sessions') json = {items: [{id: 'session', title: hostile, provider: 'codex', last_sequence: 1}], next_after: ''};
    else if (path.endsWith('after=0')) json = {items: [{id: 'event', sequence: 1, kind: 'message', payload: {text: hostile}}], next_after: 1};
    else if (path.endsWith('after=1')) json = {items: [], next_after: 1};
    else throw new Error('unexpected request ' + path);
  }
  await new Promise(setImmediate);
  return {ok: true, status: 200, json: async () => json};
}
const context = vm.createContext({document: {getElementById: get, createElement: () => new Element()},
  navigator: {locks: {request: async (name, callback) => { assert.equal(name, 'athena-session'); return callback(); }}},
  window: {confirm: () => true}, fetch, encodeURIComponent});
vm.runInContext(fs.readFileSync(process.argv[1], 'utf8'), context);
(async () => {
  for (let attempt = 0; attempt < 20 && get('hub-content').hidden; ++attempt) await new Promise(setImmediate);
  assert.equal(get('hub-content').hidden, false);
  assert.equal(refreshes, 1);
  assert.equal(get('hub-devices').children[0].children[0].textContent, hostile + ' · linux · Registered');
  await get('hub-sessions').children[0].children[0].handlers.click();
  assert.equal(get('hub-history-title').textContent, hostile);
  assert.equal(get('hub-events').children.length, 1);
  assert.ok(get('hub-events').children[0].children[1].textContent.includes(hostile));
  await vm.runInContext('hubLoadEvents()', context);
  assert.equal(get('hub-events').children.length, 1);
  assert.equal(requests.at(-1), '/api/v1/sessions/session/events?after=1');
  holdUnauthorized = true;
  const oldRequest = vm.runInContext('hubLoadEvents()', context);
  await new Promise(setImmediate);
  await assert.rejects(vm.runInContext('hubRefreshAccess()', context), /Account changed/);
  releaseUnauthorized();
  await assert.rejects(oldRequest, /Account changed/);
  assert.equal(refreshes, 2);  // the delayed 401 must not refresh or replay as B
  assert.equal(get('hub-events').children.length, 0);
  assert.equal(get('hub-sessions').children.length, 0);
  assert.equal(get('hub-devices').children.length, 0);
  assert.equal(vm.runInContext('hubSession', context), '');
  assert.equal(vm.runInContext('hubSequence', context), 0);
  assert.equal(vm.runInContext('hubAccess', context), '');
})().catch(error => { console.error(error); process.exitCode = 1; });
'''
    result = subprocess.run(
        [node, '-e', script, str(Path(__file__).parents[1] / 'web/agenthub.js')],
        capture_output=True, text=True, timeout=10,
    )
    assert result.returncode == 0, result.stderr
