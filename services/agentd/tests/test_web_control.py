"""Local web API acceptance; the external agent process is a fixture."""
import importlib.util
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock
from urllib.error import HTTPError
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('agenthub_web', ROOT / 'utils/agenthub_web.py')
web = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(web)


class WebControl(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='athena-web-')
        self.root = Path(self.temp.name)
        self.state = self.root / 'state'
        self.project = self.root / 'project'
        self.project.mkdir()
        self.home = self.root / 'home'
        self.home.mkdir()
        self.codex_home = self.home / '.codex'
        self.codex_home.mkdir()
        self.binary = self.root / 'agentd-fixture'
        self.binary.write_text('#!' + sys.executable + '\n' + r'''
import json, os, sqlite3, sys, time, uuid
from pathlib import Path
os.umask(0o077)
args = sys.argv
state = Path(args[args.index('--state') + 1])
prompt = Path(args[args.index('--prompt-file') + 1]).read_text()
db = sqlite3.connect(state / 'state.sqlite3')
db.execute('CREATE TABLE IF NOT EXISTS events(session TEXT,sequence INTEGER,id TEXT,kind TEXT,payload TEXT)')
session = uuid.uuid4().hex
db.execute('INSERT INTO events VALUES (?,?,?,?,?)', (session,1,'b'*32,'message',json.dumps({'role':'user','text':prompt})))
db.execute('INSERT INTO events VALUES (?,?,?,?,?)', (session,2,'c'*32,'message',json.dumps({'provider':'codex','event':{'item':{'type':'agent_message','text':'<script>unsafe()</script>\nResult'}}})))
db.commit()
print('Session ' + session, flush=True)
if prompt == 'WAIT':
    time.sleep(60)
''')
        self.binary.chmod(0o700)
        self.open_server()

    def open_server(self):
        self.server = web.ControlServer(self.state, self.binary, [self.project], port=0,
                                        environment=dict(os.environ, HOME=str(self.home), CODEX_HOME=str(self.codex_home)))
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.origin = self.server.origin

    def close_server(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=3)

    def tearDown(self):
        self.close_server()
        self.temp.cleanup()

    def request(self, path, body=None, *, authenticated=True, origin=None):
        headers = {'Origin': origin or self.origin}
        if authenticated:
            headers['Authorization'] = 'Bearer ' + self.server.token
        if body is not None:
            headers['Content-Type'] = 'application/json'
        request = Request(self.origin + path, data=None if body is None else json.dumps(body, ensure_ascii=False).encode(), headers=headers)
        try:
            with urlopen(request, timeout=4) as response:
                return response.status, json.load(response)
        except HTTPError as error:
            with error:
                return error.code, json.load(error)

    def start(self, prompt='Hello'):
        status, task = self.request('/api/local/tasks', {'prompt': prompt, 'project': str(self.project), 'title': 'Test task'})
        self.assertEqual(status, 201, task)
        return task

    def wait_task(self, task_id, states):
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            _, page = self.request('/api/local/tasks')
            task = next(task for task in page['items'] if task['id'] == task_id)
            if task['state'] in states:
                return task
            time.sleep(.02)
        self.fail('task did not reach expected state')

    def test_requires_capability_and_same_origin(self):
        self.assertEqual(self.request('/api/local/tasks', authenticated=False)[0], 401)
        self.assertEqual(self.request('/api/local/tasks', {}, origin='https://unrelated.example')[0], 403)
        status, config = self.request('/api/local/config')
        self.assertEqual(status, 200)
        self.assertEqual(config['project_roots'], [str(self.project)])
        self.assertNotIn(self.server.token, json.dumps(config))

    def test_diagnostics_only_expose_operational_fields(self):
        task = self.start('PRIVATE_TASK')
        finished = self.wait_task(task['id'], {'completed'})
        endpoint = f"/api/local/tasks/{task['id']}/diagnostics"
        self.assertEqual(self.request(endpoint, authenticated=False)[0], 401)
        self.assertEqual(self.request(endpoint, origin='https://example.org')[0], 403)
        self.assertEqual(self.request(endpoint.replace(task['id'], 'f'*32))[0], 404)
        status, report = self.request(endpoint)
        self.assertEqual(status, 200)
        self.assertEqual(report['task_id'], task['id'])
        self.assertEqual(report['session_id'], finished['session'])
        self.assertEqual(report['event_count'], 2)
        self.assertEqual(report['attempt'], 1)
        self.assertGreaterEqual(report['queue_ms'], 0)
        self.assertGreaterEqual(report['runtime_ms'], 0)
        self.assertIsNone(report['delivery'])
        self.assertEqual(report['console']['failure_rate'], 0)
        for value in ('PRIVATE_TASK', 'Test task', 'unsafe()', str(self.root), self.server.token):
            self.assertNotIn(value, json.dumps(report))
        self.close_server()
        self.open_server()
        self.assertEqual(self.request(endpoint)[1], report)

    def test_start_history_and_restart(self):
        task = self.start()
        self.assertEqual(self.wait_task(task['id'], {'completed'})['state'], 'completed')
        status, events = self.request(f"/api/local/tasks/{task['id']}/events?after=0")
        self.assertEqual(status, 200)
        self.assertEqual(len(events['items']), 2)
        self.assertEqual(events['items'][0]['payload']['text'], 'Hello')
        self.assertEqual(self.request(f"/api/local/tasks/{task['id']}/events?after=2")[1]['items'], [])
        self.assertFalse(list((self.state / 'web').glob('*.prompt')))
        self.close_server()
        self.open_server()
        self.assertEqual(self.request('/api/local/tasks')[1]['items'][0]['state'], 'completed')
        self.assertEqual(len(self.request(f"/api/local/tasks/{task['id']}/events")[1]['items']), 2)

    def test_stop_and_busy_conflict(self):
        task = self.start('WAIT')
        self.wait_task(task['id'], {'running'})
        self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Another', 'project': str(self.project)})[0], 409)
        self.assertEqual(self.request(f"/api/local/tasks/{task['id']}/stop", {})[0], 200)
        self.assertEqual(self.wait_task(task['id'], {'cancelled'})['state'], 'cancelled')
        self.assertEqual(self.request(f"/api/local/tasks/{task['id']}/stop", {})[0], 200)

    def test_rejects_projects_outside_allowed_roots_and_oversized_prompt(self):
        for project in (str(self.root), str(self.project / '..'), str(self.project / 'missing')):
            self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Hi', 'project': project})[0], 400)
        alias = self.project / 'escape'
        alias.symlink_to(self.root, target_is_directory=True)
        self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Hi', 'project': str(alias)})[0], 400)
        self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Я' * 33000, 'project': str(self.project)})[0], 400)
        self.assertEqual(self.request('/api/local/tasks')[1]['items'], [])

    def test_stop_server_cancels_child_and_preserves_history(self):
        task = self.start('WAIT')
        self.wait_task(task['id'], {'running'})
        self.close_server()
        self.open_server()
        self.assertEqual(self.request('/api/local/tasks')[1]['items'][0]['state'], 'cancelled')

    def test_repeated_submission_does_not_launch_another_task(self):
        body = {'id': 'd' * 32, 'prompt': 'Hello', 'project': str(self.project)}
        status, task = self.request('/api/local/tasks', body)
        self.assertEqual(status, 201)
        self.wait_task(task['id'], {'completed'})
        self.assertEqual(self.request('/api/local/tasks', body)[1]['id'], task['id'])
        self.assertEqual(len(self.request('/api/local/tasks')[1]['items']), 1)
        self.assertEqual(self.request('/api/local/tasks', {**body, 'prompt': 'Changed'})[0], 409)

    def test_bearer_bootstrap_does_not_issue_or_accept_cookies(self):
        request = Request(self.origin + '/api/local/connect', data=b'{}', headers={
            'Authorization': 'Bearer ' + self.server.token, 'Origin': self.origin, 'Content-Type': 'application/json'})
        with urlopen(request, timeout=4) as response:
            self.assertIsNone(response.headers.get('Set-Cookie'))
        request = Request(self.origin + '/api/local/config', headers={'Cookie': 'athena_control=' + self.server.token})
        with self.assertRaises(HTTPError) as error:
            urlopen(request, timeout=4)
        with error.exception:
            self.assertEqual(error.exception.code, 401)
        # urlopen may retain the original Host in unredirected_hdrs on Python 3.12.
        request = Request(self.origin + '/api/local/config', headers={
            'Host': 'unrelated.example', 'Authorization': 'Bearer ' + self.server.token})
        with self.assertRaises(HTTPError) as error:
            urlopen(request, timeout=4)
        with error.exception:
            self.assertEqual(error.exception.code, 403)

    def test_unknown_task_and_invalid_cursor(self):
        self.assertEqual(self.request('/api/local/tasks/' + 'f' * 32 + '/events')[0], 404)
        self.assertEqual(self.request('/api/local/tasks/' + 'f' * 32 + '/events?after=-1')[0], 400)

    def test_agent_profile_is_persisted_and_task_keeps_its_snapshot(self):
        status, profile = self.request('/api/local/profiles', {'name': 'Reviewer', 'model': 'fixture-model', 'disabled_mcp': []})
        self.assertEqual(status, 201, profile)
        body = {'id': 'e' * 32, 'title': 'Review', 'project': str(self.project), 'prompt': 'Hello',
                'profile_id': profile['id'], 'profile_version': profile['version']}
        status, task = self.request('/api/local/tasks', body)
        self.assertEqual(status, 201, task)
        self.wait_task(task['id'], {'completed'})
        self.assertEqual(task['run_profile']['model'], 'fixture-model')
        status, updated = self.request('/api/local/profiles', {**profile, 'model': 'another-model'})
        self.assertEqual(status, 200, updated)
        self.assertEqual(self.request('/api/local/profiles', profile)[0], 409)
        self.assertEqual(self.request('/api/local/tasks', body)[1]['run_profile']['model'], 'fixture-model')
        self.close_server()
        self.open_server()
        profiles = self.request('/api/local/profiles')[1]['items']
        self.assertEqual(next(row for row in profiles if row['id'] == profile['id'])['model'], 'another-model')
        self.assertEqual(self.request('/api/local/tasks', {**body, 'id': 'f' * 32})[0], 409)
        self.assertEqual(self.request('/api/local/profiles/' + profile['id'] + '/delete', {'version': 1})[0], 409)
        self.assertEqual(self.request('/api/local/profiles/' + profile['id'] + '/delete', {'version': updated['version']})[0], 200)
        self.assertFalse(any(row['id'] == profile['id'] for row in self.request('/api/local/profiles')[1]['items']))
        self.assertEqual(self.request('/api/local/tasks', body)[1]['run_profile']['model'], 'fixture-model')
        self.assertEqual(self.request('/api/local/profiles/' + '0' * 32 + '/delete', {'version': 1})[0], 400)

    def test_cancelled_worker_does_not_clear_new_tasks_process(self):
        tasks = self.server.tasks
        old_id, new_id = '1' * 32, '2' * 32
        prompt = tasks.directory / (old_id + '.prompt')
        prompt.write_text('Cancelled before launch')
        with tasks.guard, tasks.db:
            for task_id, state in [(old_id, 'cancelled'), (new_id, 'running')]:
                tasks.db.execute('INSERT INTO tasks(id,title,project,state,created_at) VALUES (?,?,?,?,?)',
                                 (task_id, 'Race fixture', str(self.project), state, time.time()))
            process = Mock()
            tasks.process, tasks.process_task = process, new_id
        tasks.execute(old_id, prompt)
        self.assertIs(tasks.process, process)
        self.assertEqual(tasks.stop(new_id)['state'], 'stopping')
        process.terminate.assert_called_once()
        with tasks.guard, tasks.db:
            tasks.db.execute("UPDATE tasks SET state='cancelled' WHERE id=?", (new_id,))
            tasks.process = tasks.process_task = None

    def test_deleted_profile_cannot_be_recreated_by_stale_edit(self):
        _, profile = self.request('/api/local/profiles', {'name': 'Temporary'})
        self.assertEqual(self.request('/api/local/profiles/' + profile['id'] + '/delete', {'version': profile['version']})[0], 200)
        self.assertEqual(self.request('/api/local/profiles', profile)[0], 409)
        self.assertFalse(any(row['id'] == profile['id'] for row in self.request('/api/local/profiles')[1]['items']))

    def test_catalog_exposes_metadata_without_mcp_credentials(self):
        skill = self.project / '.agents/skills/review'
        skill.mkdir(parents=True)
        (skill / 'SKILL.md').write_text('---\nname: review\ndescription: >\n  Review changes safely.\n---\nPRIVATE_SKILL_BODY\n')
        (self.project / 'AGENTS.md').write_text('PRIVATE_PROJECT_INSTRUCTIONS')
        config = self.codex_home / 'config.toml'
        original = '[mcp_servers.fixture]\ncommand="/private/command"\nargs=["PRIVATE_ARGUMENT"]\n[mcp_servers.fixture.env]\nTOKEN="PRIVATE_CREDENTIAL"\n[mcp_servers.http]\nurl="https://example.test?token=PRIVATE_URL_TOKEN"\n'
        config.write_text(original)
        status, catalog = self.request('/api/local/catalog?project=' + str(self.project))
        self.assertEqual(status, 200, catalog)
        record = next(row for row in catalog['skills'] if row['name'] == 'review')
        self.assertEqual(record['description'], 'Review changes safely.')
        self.assertTrue(record['invocable'])
        self.assertEqual({row['name'] for row in catalog['mcp']}, {'fixture', 'http'})
        for secret in ('PRIVATE_CREDENTIAL', 'PRIVATE_ARGUMENT', 'PRIVATE_URL_TOKEN', 'PRIVATE_SKILL_BODY', 'PRIVATE_PROJECT_INSTRUCTIONS', '/private/command'):
            self.assertNotIn(secret, json.dumps(catalog))
        status, profile = self.request('/api/local/profiles', {'name': 'No fixture MCP', 'model': '', 'disabled_mcp': ['fixture']})
        self.assertEqual(status, 201)
        body = {'prompt': 'Hello', 'project': str(self.project), 'profile_id': profile['id'], 'profile_version': profile['version']}
        self.assertEqual(self.request('/api/local/tasks', body)[0], 201)
        self.assertEqual(config.read_text(), original)
        self.assertEqual(self.request('/api/local/catalog?project=' + str(self.root))[0], 400)

    def test_configuration_is_private_and_survives_catalog_changes(self):
        config = self.codex_home / 'config.toml'
        config.write_text('[mcp_servers.fixture]\ncommand="PRIVATE_COMMAND"\n')
        skill = self.project / '.agents/skills/check'
        skill.mkdir(parents=True)
        (skill / 'SKILL.md').write_text('---\nname: check\ndescription: PRIVATE_DESCRIPTION\n---\nPRIVATE_BODY')
        (self.project / 'AGENTS.md').write_text('PRIVATE_INSTRUCTIONS')
        _, profile = self.request('/api/local/profiles', {'name': 'Restricted', 'disabled_mcp': ['fixture']})
        body = {'id': 'a' * 32, 'prompt': '$check PRIVATE_PROMPT $unknown', 'project': str(self.project),
                'profile_id': profile['id'], 'profile_version': profile['version']}
        status, task = self.request('/api/local/tasks', body)
        self.assertEqual(status, 201)
        self.wait_task(task['id'], {'completed'})
        endpoint = '/api/local/tasks/' + task['id'] + '/configuration'
        self.assertEqual(self.request(endpoint, authenticated=False)[0], 401)
        self.assertEqual(self.request(endpoint.replace(task['id'], 'b' * 32))[0], 404)
        snapshot = self.request(endpoint)[1]['snapshot']
        self.assertEqual(snapshot['config_sources'], [{'scope': 'user', 'path': str(config)}])
        self.assertEqual(snapshot['instructions'][0]['scope'], 'project')
        self.assertEqual([row['name'] for row in snapshot['skills']], ['check'])
        self.assertTrue(snapshot['mcp'][0]['blocked_by_profile'])
        self.assertFalse(snapshot['adapter']['subagents'])
        self.assertNotIn('PRIVATE_', json.dumps(snapshot))
        config.unlink()
        (skill / 'SKILL.md').unlink()
        self.close_server()
        self.open_server()
        self.assertEqual(self.request('/api/local/tasks', body)[1]['id'], task['id'])
        self.assertEqual(self.request(endpoint)[1]['snapshot'], snapshot)
        next_task = self.start()
        self.wait_task(next_task['id'], {'completed'})
        current = self.request('/api/local/tasks/' + next_task['id'] + '/configuration')[1]['snapshot']
        self.assertEqual(current['mcp'], [])
        self.assertEqual(current['skills'], [])

    def test_profile_rejects_unsupported_permissions_and_missing_mcp(self):
        self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Hi', 'project': str(self.project), 'profile_version': 1})[0], 400)
        for fields in ({'sandbox': 'danger-full-access'}, {'model': '--trust'}, {'disabled_mcp': ['quoted.server']}, {'subagents': True}):
            self.assertEqual(self.request('/api/local/profiles', {'name': 'Bad', **fields})[0], 400)
        _, profile = self.request('/api/local/profiles', {'name': 'Missing MCP', 'disabled_mcp': ['missing']})
        self.assertEqual(self.request('/api/local/tasks', {'prompt': 'Hello', 'project': str(self.project), 'profile_id': profile['id'], 'profile_version': profile['version']})[0], 409)
        self.assertEqual(self.request('/api/local/tasks')[1]['items'], [])

    def test_upgrade_keeps_legacy_tasks_and_request_ids(self):
        task = self.start()
        self.wait_task(task['id'], {'completed'})
        self.close_server()
        with sqlite3.connect(self.state / 'web/tasks.sqlite3') as database:
            database.execute('ALTER TABLE tasks DROP COLUMN started_at')
            database.execute("UPDATE events SET id='PRIVATE_INVALID_ID' WHERE sequence=1")
            database.execute('ALTER TABLE tasks DROP COLUMN run_profile')
            database.execute('DROP TABLE profiles')
            database.execute('DROP TABLE task_configuration')
        self.open_server()
        legacy = self.request('/api/local/tasks')[1]['items'][0]
        self.assertEqual(legacy['run_profile'], {})
        self.assertIsNone(self.request('/api/local/tasks/' + legacy['id'] + '/configuration')[1]['snapshot'])
        self.assertEqual(legacy['id'], task['id'])
        report = self.request('/api/local/tasks/' + legacy['id'] + '/diagnostics')[1]
        self.assertIsNone(report['queue_ms'])
        self.assertIsNone(report['runtime_ms'])
        self.assertIsNone(report['recent_events'][0]['id'])
        repeated = self.request('/api/local/tasks', {'id': task['id'], 'prompt': 'Hello', 'title': 'Test task', 'project': str(self.project)})
        self.assertEqual(repeated[0], 201)
        self.assertEqual(repeated[1]['run_profile'], {})
        self.assertEqual(len(self.request('/api/local/tasks')[1]['items']), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
