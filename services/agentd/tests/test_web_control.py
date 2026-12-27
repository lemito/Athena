"""Local web API acceptance; the external agent process is a fixture."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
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
        self.server = web.ControlServer(self.state, self.binary, [self.project], port=0)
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

    def test_cookie_bootstrap_and_invalid_host(self):
        request = Request(self.origin + '/api/local/connect', data=b'{}', headers={
            'Authorization': 'Bearer ' + self.server.token, 'Origin': self.origin, 'Content-Type': 'application/json'})
        with urlopen(request, timeout=4) as response:
            cookie = response.headers['Set-Cookie']
            self.assertIn('HttpOnly', cookie)
            self.assertIn('SameSite=Strict', cookie)
        request = Request(self.origin + '/api/local/config', headers={'Cookie': cookie.split(';')[0]})
        with urlopen(request, timeout=4) as response:
            self.assertEqual(response.status, 200)
        request.add_header('Host', 'unrelated.example')
        with self.assertRaises(HTTPError) as error:
            urlopen(request, timeout=4)
        with error.exception:
            self.assertEqual(error.exception.code, 403)

    def test_unknown_task_and_invalid_cursor(self):
        self.assertEqual(self.request('/api/local/tasks/' + 'f' * 32 + '/events')[0], 404)
        self.assertEqual(self.request('/api/local/tasks/' + 'f' * 32 + '/events?after=-1')[0], 400)


if __name__ == '__main__':
    unittest.main(verbosity=2)
