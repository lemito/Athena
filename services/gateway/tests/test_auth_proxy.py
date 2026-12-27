from pathlib import Path
from http.cookies import SimpleCookie
import shutil
import subprocess

import pytest


INVITE_CODE = 'a' * 40


@pytest.mark.parametrize('tabs,web_locks', [(1, False), (1, True), (2, True)])
def test_browser_refresh_serializes_sessions(tabs, web_locks):
    node = shutil.which('node')
    if not node:
        pytest.skip('requires Node.js to execute the browser client')
    script = r'''
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(process.argv[1], 'utf8');
const tabCount = Number(process.argv[2]);
const useLocks = process.argv[3] === 'True';
let queue = Promise.resolve();
const locks = {
  request(name, callback) {
    assert.equal(name, 'athena-session');
    const pending = queue.then(callback);
    queue = pending.catch(() => {});
    return pending;
  },
};
let cookie = 0;
let validRefresh = 0;
let refreshCalls = 0;
let replayed = false;
async function fetch(path) {
  if (path === '/links?limit=25') {
    return {ok: true, status: 200, json: async () => ({links: []})};
  }
  assert.equal(path, '/auth/refresh');
  ++refreshCalls;
  const presented = cookie;
  await new Promise(setImmediate);
  if (presented !== validRefresh) {
    replayed = true;
    return {ok: false, status: 401};
  }
  cookie = ++validRefresh;
  return {ok: true, status: 200, json: async () => ({user: {id: 'owner'}, access_token: `access-${cookie}`})};
}
function tab() {
  const element = {
    addEventListener() {}, children: [], replaceChildren() { this.children = []; }, append(...nodes) { this.children.push(...nodes); }, setAttribute() {},
  };
  const context = vm.createContext({
    navigator: useLocks ? {locks} : {},
    document: {getElementById: () => element, createElement: () => element},
    fetch, URLSearchParams,
  });
  // Execute the shipped client, including its startup refresh, in each tab.
  vm.runInContext(source, context);
  return context;
}
(async () => {
  const contexts = Array.from({length: tabCount}, tab);
  const refreshed = await Promise.all(contexts.flatMap(context => [
    vm.runInContext('refreshSession()', context),
    vm.runInContext('refreshSession()', context),
  ]));
  assert.equal(replayed, false, 'parallel tabs replayed a rotated refresh cookie');
  assert.ok(refreshed.every(Boolean), 'a tab lost its session');
  assert.equal(refreshCalls, tabCount, 'requests within one tab must share a refresh');
})().catch(error => { console.error(error); process.exitCode = 1; });
'''
    result = subprocess.run(
        [node, '-e', script, str(Path(__file__).parents[1] / 'web/links.js'),
         str(tabs), str(web_locks)],
        capture_output=True, text=True, timeout=10,
    )
    assert result.returncode == 0, result.stderr


@pytest.mark.parametrize('operation,status', [
    ('refresh', 200), ('refresh', 401), ('refresh', 503),
    ('logout', 204), ('logout', 401), ('logout', 503),
])
async def test_browser_session_cookie_lifecycle(service_client, mockserver, operation, status):
    old_refresh = 'old-refresh-' + 'a' * 32
    new_refresh = 'new-refresh-' + 'b' * 32

    @mockserver.handler(f'/auth-service/auth/{operation}')
    def _mock_session(request):
        assert request.method == 'POST'
        # The browser body must not override its HttpOnly session cookie.
        assert request.json == {'refresh_token': old_refresh}
        if status == 200:
            return mockserver.make_response(status=status, json={
                'access_token': 'access-test', 'refresh_token': new_refresh,
            })
        return mockserver.make_response(status=status)

    response = await service_client.post(
        f'/auth/{operation}',
        headers={
            'Origin': 'http://localhost:8082',
            'Cookie': f'__Secure-athena-refresh={old_refresh}',
        },
        json={'refresh_token': 'client-controlled'},
    )
    assert response.status == status
    assert response.headers['Cache-Control'] == 'no-store'
    assert _mock_session.times_called == 1
    if status == 503:
        # A temporary outage must preserve the session for a later retry.
        assert 'Set-Cookie' not in response.headers
        return

    cookie = SimpleCookie(response.headers['Set-Cookie'])['__Secure-athena-refresh']
    assert cookie['path'] == '/auth'
    assert cookie['secure'] and cookie['httponly']
    assert cookie['samesite'] == 'Strict'
    if status == 200:
        assert cookie.value == new_refresh
        assert int(cookie['max-age']) > 0
        assert response.json() == {'access_token': 'access-test'}
    else:
        assert cookie.value == ''
        assert cookie['max-age'] == '0'


@pytest.mark.parametrize('operation', ['refresh', 'logout'])
@pytest.mark.parametrize('origin', [None, 'https://unrelated.example'])
async def test_browser_session_rejects_untrusted_origin(service_client, mockserver, operation, origin):
    @mockserver.handler(f'/auth-service/auth/{operation}')
    def _mock_session(_request):
        return mockserver.make_response(status=204)

    headers = {'Cookie': '__Secure-athena-refresh=' + 'a' * 40}
    if origin is not None:
        headers['Origin'] = origin
    response = await service_client.post(f'/auth/{operation}', headers=headers, json={})
    assert response.status == 403
    assert _mock_session.times_called == 0


async def test_register_forwards_invite_code_and_sets_refresh_cookie(service_client, mockserver):
    @mockserver.handler('/auth-service/auth/register')
    def _mock_register(request):
        body = request.json
        assert body['invite_code'] == INVITE_CODE
        assert body['email'] == 'invitee@example.com'
        return mockserver.make_response(
            status=201,
            json={
                'access_token': 'access-test',
                'refresh_token': 'refresh-test',
                'token_type': 'Bearer',
                'expires_in': 900,
                'user': {'id': '1', 'email': 'invitee@example.com'},
            },
        )

    response = await service_client.post(
        '/auth/register',
        headers={'Origin': 'http://localhost:8082'},
        json={
            'email': 'invitee@example.com',
            'password': 'correct horse battery staple',
            'invite_code': INVITE_CODE,
        },
    )
    assert response.status == 201
    assert 'refresh_token' not in response.json()
    cookie = response.headers['Set-Cookie']
    assert '__Secure-athena-refresh=refresh-test' in cookie
    assert 'HttpOnly' in cookie
    assert 'Secure' in cookie
    assert 'SameSite=Strict' in cookie
    assert _mock_register.times_called == 1


async def test_register_rejects_cross_origin(service_client, mockserver):
    @mockserver.handler('/auth-service/auth/register')
    def _mock_register(_request):
        return mockserver.make_response(status=201, json={})

    response = await service_client.post(
        '/auth/register',
        headers={'Origin': 'https://unrelated.example'},
        json={
            'email': 'invitee@example.com',
            'password': 'correct horse battery staple',
            'invite_code': INVITE_CODE,
        },
    )
    assert response.status == 403
    assert _mock_register.times_called == 0


async def test_register_propagates_invalid_invite(service_client, mockserver):
    @mockserver.handler('/auth-service/auth/register')
    def _mock_register(_request):
        return mockserver.make_response(
            status=400,
            json={'code': 'invalid_invite', 'message': 'invalid or expired invite code'},
        )

    response = await service_client.post(
        '/auth/register',
        json={
            'email': 'invitee@example.com',
            'password': 'correct horse battery staple',
            'invite_code': INVITE_CODE,
        },
    )
    assert response.status == 400
    assert response.json()['code'] == 'invalid_invite'


def test_notes_browser_preserves_draft():
    node = shutil.which('node')
    if not node:
        pytest.skip('requires Node.js')
    script = r'''
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const elements = new Map();
function element(id) {
  if (!elements.has(id)) elements.set(id, {value: '', listeners: {},
    addEventListener(name, fn) { this.listeners[name] = fn; }, setAttribute() {},
    children: [], replaceChildren() { this.children = []; }, append(...nodes) { this.children.push(...nodes); }, setAttribute() {},
  });
  return elements.get(id);
}
const context = vm.createContext({navigator: {},
  document: {getElementById: element, createElement: () => element('created')},
  fetch: async () => ({status: 401, ok: false}), URLSearchParams, TextEncoder,
  confirm: () => false,
});
vm.runInContext(fs.readFileSync(process.argv[1], 'utf8'), context);
(async () => {
  await new Promise(setImmediate);
  for (const status of [409, 503]) {
    vm.runInContext(`showNote({id:'abc',title:'Saved',body:'Server',tags:[],version:1});
      $('note-body').value = 'Local <script>draft</script>';
      noteDirty = true;
      request = async () => { const e = new Error('failed'); e.status = ${status}; throw e; };`, context);
    element('note-editor').listeners.submit({preventDefault() {}, submitter: element('save-note')});
    await new Promise(setImmediate);
    assert.equal(element('note-body').value, 'Local <script>draft</script>');
    assert.equal(vm.runInContext('noteDirty', context), true);
    assert.equal(vm.runInContext('activeNote.version', context), 1);
    if (status === 409) assert.equal(element('note-conflict').hidden, false);
  }
  vm.runInContext(`request = async () => ({json: async () =>
    ({id:'abc',title:'Changed',body:'<script>server</script>',tags:[],version:2})});`, context);
  element('compare-note').listeners.click();
  await new Promise(setImmediate);
  assert.ok(element('server-note').textContent.includes('<script>server</script>'));
  assert.equal(element('note-body').value, 'Local <script>draft</script>');
  element('use-server-note').listeners.click();
  assert.equal(element('note-body').value, 'Local <script>draft</script>');
})().catch(error => { console.error(error); process.exitCode = 1; });
'''
    result = subprocess.run([node, '-e', script, str(Path(__file__).parents[1] / 'web/links.js')],
                            capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stderr


def test_notes_markdown_and_import_export():
    node = shutil.which('node')
    if not node:
        pytest.skip('requires Node.js')
    script = r'''
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const elements = new Map();
function make(tag) { return {tag, value:'', textContent:'', children:[], listeners:{},
  append(...nodes) { this.children.push(...nodes); },
  replaceChildren() { this.children = []; },
  addEventListener(name, fn) { this.listeners[name] = fn; }, setAttribute() {},
}; }
function element(id) { if (!elements.has(id)) elements.set(id, make(id)); return elements.get(id); }
const context = vm.createContext({navigator:{}, URL, URLSearchParams, TextEncoder,
  document:{getElementById:element, createElement:make, createTextNode:text=>({tag:'#text',textContent:text})},
  fetch:async()=>({status:401,ok:false}), confirm:()=>true,
});
vm.runInContext(fs.readFileSync(process.argv[1], 'utf8'), context);
(async()=>{
  await new Promise(setImmediate);
  assert.equal(vm.runInContext("markdownUrl('javascript:alert(1)')",context),null);
  assert.equal(vm.runInContext("markdownUrl('data:image/svg+xml,bad')",context),null);
  assert.equal(vm.runInContext("markdownUrl('https://example.com/a.png')",context),'https://example.com/a.png');
  vm.runInContext(`renderMarkdown('# Title\\n![cat](https://example.com/a.png)\\n<script>alert(1)</script>\\n[x](javascript:bad)\\n**bold**', $('note-rendered'))`,context);
  function all(node) { return [node,...(node.children||[]).flatMap(all)]; }
  const nodes=all(element('note-rendered'));
  assert.equal(nodes.filter(n=>n.tag==='img').length,1);
  assert.equal(nodes.find(n=>n.tag==='img').src,'https://example.com/a.png');
  assert.equal(nodes.find(n=>n.tag==='img').referrerPolicy,'no-referrer');
  assert.ok(!nodes.some(n=>n.tag==='script'||n.tag==='a'));
  assert.ok(nodes.some(n=>n.textContent==='<script>alert(1)</script>'));
  const note={title:'Тема',body:'# Текст\n![cat](https://example.com/a.png)',tags:['тег']};
  context.payload=JSON.stringify({notes:[{...note,id:'foreign',owner_id:'other',version:99}]});
  let imported=vm.runInContext("parseNoteImport(payload,'notes.json')",context);
  assert.deepEqual(JSON.parse(JSON.stringify(imported.notes)),[note]);
  context.md=`---\ntitle: ${JSON.stringify(note.title)}\ntags: ${JSON.stringify(note.tags)}\n---\n\n${note.body}`;
  imported=vm.runInContext("parseNoteImport(md,'note.md')",context);
  assert.deepEqual(JSON.parse(JSON.stringify(imported.notes)),[note]);
  assert.throws(()=>vm.runInContext("parseNoteImport('{bad','note.json')",context));
  assert.throws(()=>vm.runInContext("parseNoteImport('{\"notes\":[]}', 'note.json')",context));
  assert.throws(()=>vm.runInContext("validateImportedNote({title:'x',body:'x'.repeat(65537),tags:[]})",context));
  context.sessionStorage = {data: new Map(),
    getItem(key) { return this.data.get(key) || null; },
    setItem(key,value) { this.data.set(key,value); }, removeItem(key) { this.data.delete(key); }};
  vm.runInContext(`owner='alice'; showNote({id:'abc',title:'Saved',body:'Text',tags:['a,b','two words'],version:3});
    noteDirty=true; storeDraft(); showNote(null); restoreDraft();`,context);
  assert.deepEqual(JSON.parse(vm.runInContext('JSON.stringify(draftContent().tags)',context)),['a,b','two words']);
  assert.equal(element('note-body').value,'Text');
  vm.runInContext(`setAccount(false); owner='bob'; restoreDraft();`,context);
  assert.equal(element('note-body').value,'');
  vm.runInContext(`owner='alice'; restoreDraft();`,context);
  assert.equal(element('note-body').value,'Text');
  const originalRequest = vm.runInContext('request',context);
  for (const status of [429, 500, 503]) {
    context.fetch=async path=>path==='/auth/refresh' ? {status,ok:false} : {status:401,ok:false};
    await assert.rejects(vm.runInContext("request('/notes',{method:'POST',body:'private'})",context));
    assert.equal(vm.runInContext('owner',context),'alice');
  }
  context.fetch=async path=> {
    if (path==='/auth/refresh') throw new Error('network unavailable');
    return {status:401,ok:false};
  };
  await assert.rejects(vm.runInContext("request('/notes',{method:'POST',body:'private'})",context),/network/);
  assert.equal(vm.runInContext('owner',context),'alice');
  let sends=0;
  context.fetch=async path=> {
    if(path==='/auth/refresh') return {ok:true,status:200,json:async()=>({user:{id:'bob'},access_token:'bob-token'})};
    ++sends; return {status:401,ok:false};
  };
  await assert.rejects(vm.runInContext("request('/notes',{method:'POST',body:'private'})",context),/Account changed/);
  assert.equal(sends,1);
  assert.equal(element('note-body').value,'');
  vm.runInContext(`owner='alice'; restoreDraft();`,context);
  let complete;
  context.pending=new Promise(resolve=>{complete=resolve;});
  vm.runInContext(`request=async()=>pending;`,context);
  element('note-editor').listeners.submit({preventDefault(){},submitter:element('save')});
  element('note-body').value='New edits';
  element('note-editor').listeners.input();
  complete({json:async()=>({id:'abc',title:'Saved',body:'Text',tags:['a,b','two words'],version:4})});
  await new Promise(setImmediate);
  assert.equal(element('note-body').value,'New edits');
  assert.equal(vm.runInContext('noteDirty',context),true);
  vm.runInContext('showNote(null); restoreDraft();',context);
  assert.equal(element('note-body').value,'New edits');
  let compareComplete;
  context.pending=new Promise(resolve=>{compareComplete=resolve;});
  vm.runInContext(`showNote({id:'abc',title:'Saved',body:'Old',tags:[],version:4}); request=async()=>pending;`,context);
  element('compare-note').listeners.click();
  vm.runInContext('showNote(null)',context);
  compareComplete({json:async()=>({id:'abc',title:'Late',body:'Old',tags:[],version:5})});
  await new Promise(setImmediate);
  assert.equal(element('server-note').textContent,'');
  assert.equal(element('note-body').value,'');
  const pages=[];
  context.getPage=()=>new Promise(resolve=>pages.push(resolve));
  vm.runInContext('request=async()=>({json:getPage})',context);
  const first=vm.runInContext('loadNotes()',context);
  const second=vm.runInContext('loadNotes()',context);
  await new Promise(setImmediate);
  pages[1]({notes:[{id:'new',title:'New result'}],cursor:null});
  await second;
  pages[0]({notes:[{id:'old',title:'Old result'}],cursor:null});
  await first;
  assert.equal(element('note-list').children.length,1);
  assert.equal(element('note-list').children[0].children[0].textContent,'New result');
  context.sessionStorage.setItem=()=>{throw new Error('storage disabled');};
  vm.runInContext(`$('note-body').value='Memory draft'; noteDirty=true; storeDraft(); showNote(null); restoreDraft();`,context);
  assert.equal(element('note-body').value,'Memory draft');
  context.md='# Imported\nText';
  assert.equal(vm.runInContext("parseNoteImport(md,'note.md').notes[0].title",context),'Imported');
})().catch(e=>{console.error(e);process.exitCode=1;});
'''
    result = subprocess.run([node, '-e', script, str(Path(__file__).parents[1] / 'web/links.js')],
                            capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stderr


async def test_personal_workspace_proxy(service_client, mockserver):
    @mockserver.handler('/auth-service/auth/workspace')
    def workspace(request):
        assert request.method == 'GET'
        assert request.headers['Authorization'] == 'Bearer workspace-token'
        assert 'x-user-id' not in request.headers
        return mockserver.make_response(json={
            'id': 'personal-owner', 'owner_id': 'owner',
            'kind': 'personal', 'role': 'Owner',
        })

    response = await service_client.get('/auth/workspace', headers={
        'Authorization': 'Bearer workspace-token', 'x-user-id': 'someone-else',
    })
    assert response.status == 200
    assert response.json()['owner_id'] == 'owner'
    assert response.headers['Cache-Control'] == 'no-store'
    response = await service_client.post('/auth/workspace', json={})
    assert response.status == 405
