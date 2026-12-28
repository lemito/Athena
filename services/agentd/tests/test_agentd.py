"""Local CLI acceptance with an HTTP protocol fixture and a deterministic Codex process."""
import json
import contextlib
import importlib.util
import os
from pathlib import Path
import signal
import socket
import sqlite3
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.request import Request, urlopen

BINARY = Path(sys.argv.pop(1)).resolve()


class Server(ThreadingHTTPServer):
    daemon_threads = True
    def __init__(self):
        super().__init__(('127.0.0.1', 0), Handler)
        self.access = 'access-' + 'a' * 40
        self.refresh = 'refresh-' + 'b' * 40
        self.devices = {}
        self.sessions = {}
        self.events = {}
        self.drop_event = False
        self.drop_refresh = False
        self.drop_registration = False
        self.drop_revocation = False
        self.revoked_devices = set()
        self.refresh_calls = 0
        self.revoked = False
        self.requests = []
        self.unavailable = False
        self.drop_sequence = None
        self.event_attempts = []
        self.event_entered = None
        self.event_release = None


class Handler(BaseHTTPRequestHandler):
    def handle(self):
        try:
            super().handle()
        except (ConnectionResetError, BrokenPipeError):
            # Clients intentionally abort failed TLS handshakes.
            pass

    def log_message(self, *args):
        pass

    def send(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def drop(self):
        self.connection.shutdown(socket.SHUT_RDWR)
        self.connection.close()

    def do_DELETE(self):
        self.do_POST()

    def do_POST(self):
        length = int(self.headers.get('Content-Length', 0))
        body = json.loads(self.rfile.read(length) or b'{}')
        server = self.server
        server.requests.append(self.path)
        if self.path == '/auth/login':
            return self.send(200, {'access_token': server.access, 'refresh_token': server.refresh, 'user': {'id': 'owner'}})
        if self.path == '/auth/refresh':
            server.refresh_calls += 1
            if body['refresh_token'] != server.refresh:
                return self.send(401, {})
            server.refresh += '-rotated'
            if server.drop_refresh:
                server.drop_refresh = False
                return self.drop()
            return self.send(200, {'access_token': server.access, 'refresh_token': server.refresh, 'user': {'id': 'owner'}})
        if self.headers.get('Authorization') != 'Bearer ' + server.access:
            return self.send(401, {})
        if server.unavailable:
            return self.send(503, {})
        if self.path == '/api/v1/devices':
            device = body['id']
            if device in server.revoked_devices:
                return self.send(409, {'code': 'device_revoked'})
            if device in server.devices:
                return self.send(200, {'id': device})
            server.devices[device] = 'c' * 64
            if server.drop_registration:
                server.drop_registration = False
                return self.drop()
            return self.send(201, {'id': device, 'device_token': server.devices[device]})
        if self.command == 'DELETE':
            device = self.path.rsplit('/', 1)[1]
            server.devices.pop(device, None)
            server.revoked_devices.add(device)
            if server.drop_revocation:
                server.drop_revocation = False
                return self.drop()
            return self.send(204, {})
        if server.revoked:
            return self.send(403, {})
        if self.path == '/api/v1/sessions':
            if self.headers.get('X-Device-Token') != server.devices.get(body['device_id']):
                return self.send(403, {})
            existing = body['id'] in server.sessions
            server.sessions[body['id']] = body
            return self.send(200 if existing else 201, {'id': body['id']})
        if self.path.endswith('/events'):
            server.event_attempts.append(body)
            session = self.path.split('/')[-2]
            if self.headers.get('X-Device-Token') != server.devices.get(server.sessions[session]['device_id']):
                return self.send(403, {})
            key = (session, body['sequence'])
            existing = server.events.get(key)
            if existing is not None and existing != body:
                return self.send(409, {})
            if existing is None:
                last = max((sequence for owner, sequence in server.events if owner == session), default=0)
                if body['sequence'] != last + 1:
                    return self.send(409, {})
                server.events[key] = body
            if server.drop_event or body['sequence'] == server.drop_sequence:
                server.drop_event = False
                server.drop_sequence = None
                return self.drop()
            if server.event_entered is not None:
                server.event_entered.set()
                server.event_release.wait(timeout=5)
            return self.send(200 if existing else 201, {'id': body['id'], 'sequence': body['sequence']})
        self.send(404, {})


class Agentd(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='athena-agentd-')
        self.root = Path(self.temp.name)
        self.state = self.root / 'state'
        self.codex = self.root / 'codex-fixture'
        self.codex.write_text('#!' + sys.executable + '\n' + '''
import json, os, sys, time
if '--version' in sys.argv:
    print(os.getenv('FIXTURE_VERSION', 'codex-cli 0.180.0'))
    raise SystemExit(0)
arguments = list(sys.argv[1:])
disabled_features = []
while '--disable' in arguments:
    index = arguments.index('--disable')
    disabled_features.append(arguments[index + 1])
    del arguments[index:index + 2]
if disabled_features:
    assert disabled_features == ['multi_agent', 'multi_agent_v2']
if '--model' in arguments:
    index = arguments.index('--model')
    assert arguments[index + 1] == os.environ['FIXTURE_MODEL']
    del arguments[index:index + 2]
if '-c' in arguments:
    index = arguments.index('-c')
    assert arguments[index + 1] == 'mcp_servers.' + os.environ['FIXTURE_EXPECT_MCP'] + '.enabled=false'
    del arguments[index:index + 2]
assert arguments == ['exec', '--json', '--color', 'never', '--sandbox', 'read-only', '--no-subagents', '--cd', os.environ['FIXTURE_PROJECT'], '-']
if os.getenv('FIXTURE_ARGUMENTS'):
    open(os.environ['FIXTURE_ARGUMENTS'], 'w').write(json.dumps(sys.argv[1:]))
if os.getenv('FIXTURE_RECORD'):
    open(os.environ['FIXTURE_RECORD'], 'w').write('started')
if os.getenv('FIXTURE_NO_READ'):
    time.sleep(60)
prompt = sys.stdin.read()
def emit(value):
    print(json.dumps(value, ensure_ascii=False), flush=True)
emit({'type':'thread.started','thread_id':'fixture-thread'})
if os.getenv('FIXTURE_RELEASE'):
    from pathlib import Path
    while not Path(os.environ['FIXTURE_RELEASE']).exists():
        time.sleep(.02)
if os.getenv('FIXTURE_SLOW'):
    time.sleep(60)
emit({'type':'item.completed','item':{'type':'reasoning','text':'PRIVATE_REASONING_MARKER'}})
emit({'type':'item.completed','item':{'type':'agent_message','text':'Result ' + os.getenv('FIXTURE_API_KEY', '') + ('Я' * 18000 if os.getenv('FIXTURE_LONG') else ''),'api_key':'sensitive-field-value'}})
if os.getenv('FIXTURE_RECOVERED_ERROR'):
    emit({'type':'error','message':'Reconnecting'})
emit({'type':'turn.completed','usage':{'input_tokens':10,'output_tokens':5}})
''')
        self.codex.chmod(0o700)
        self.prompt = self.root / 'prompt.txt'
        self.prompt.write_text('Summarize this test fixture')
        self.server = Server()
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.env = dict(os.environ, FIXTURE_PROJECT=str(self.root), FIXTURE_API_KEY='fixture-sensitive-credential')
        self.call('login', '--server', f'http://127.0.0.1:{self.server.server_port}', '--email', 'test@example.com', stdin='password\n')
        self.call('register', '--name', 'Linux fixture', '--codex', str(self.codex))

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=3)
        self.temp.cleanup()

    def call(self, command, *args, expected=0, stdin=None, env=None):
        result = subprocess.run([str(BINARY), command, '--state', str(self.state), *args], input=stdin,
                                env=env or self.env, text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, expected, result.stderr)
        self.assertNotIn(self.env['FIXTURE_API_KEY'], result.stdout + result.stderr)
        return result

    def run_offline(self, **kwargs):
        return self.call('run', '--codex', str(self.codex), '--project', str(self.root),
                         '--prompt-file', str(self.prompt), '--title', 'Fixture session', '--offline', **kwargs)

    @contextlib.contextmanager
    def held_run(self, offline=False):
        release = self.root / 'release'
        command = [str(BINARY), 'run', '--state', str(self.state), '--codex', str(self.codex),
                   '--project', str(self.root), '--prompt-file', str(self.prompt), '--title', 'Reconnect']
        if offline:
            command.append('--offline')
        process = subprocess.Popen(command, env=dict(self.env, FIXTURE_RELEASE=str(release)),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            yield process, release
        finally:
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
                process.communicate(timeout=7)

    def wait_for(self, condition, process):
        deadline = time.monotonic() + 7
        while time.monotonic() < deadline:
            if condition():
                return
            self.assertIsNone(process.poll(), 'daemon stopped before the expected delivery')
            time.sleep(.02)
        self.fail('daemon did not deliver queued events while Codex was idle')

    def test_online_run_reconnects_while_provider_is_idle(self):
        self.server.unavailable = True
        with self.held_run() as (process, release):
            self.wait_for(lambda: '/api/v1/sessions' in self.server.requests, process)
            self.server.unavailable = False
            self.wait_for(lambda: len(self.server.events) >= 3, process)
            self.assertFalse(release.exists(), 'provider must still be waiting')
            release.touch()
            _, error = process.communicate(timeout=7)
            self.assertEqual(process.returncode, 0, error)
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
        self.assertEqual(list(self.server.events.values())[-1]['payload']['state'], 'completed')

    def test_online_run_retries_lost_ack_during_capture_without_duplicates(self):
        self.server.drop_sequence = 3
        with self.held_run() as (process, release):
            self.wait_for(lambda: len(self.server.event_attempts) >= 4, process)
            self.assertEqual(len(self.server.events), 3)
            self.assertEqual(self.server.event_attempts[2], self.server.event_attempts[3])
            release.touch()
            _, error = process.communicate(timeout=7)
            self.assertEqual(process.returncode, 0, error)
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
        sequences = [sequence for _, sequence in self.server.events]
        self.assertEqual(sequences, list(range(1, len(sequences) + 1)))
        self.assertEqual(list(self.server.events.values())[-1]['payload']['state'], 'completed')

    def test_online_run_stops_on_revocation_after_transient_failure(self):
        self.server.drop_sequence = 3
        with self.held_run() as (process, _):
            self.wait_for(lambda: len(self.server.events) >= 3, process)
            self.server.revoked = True
            _, error = process.communicate(timeout=7)
            self.assertEqual(process.returncode, 1, error)
            self.assertIn('HTTP 403', error)
        status = json.loads(self.call('status').stdout)
        self.assertGreater(status['pending_events'], 0)
        self.assertEqual(status['sessions'][0]['state'], 'failed')

    def test_explicit_offline_run_never_reconnects(self):
        requests = list(self.server.requests)
        with self.held_run(offline=True) as (process, release):
            time.sleep(1.3)
            self.assertIsNone(process.poll())
            self.assertEqual(self.server.requests, requests)
            release.touch()
            _, error = process.communicate(timeout=7)
            self.assertEqual(process.returncode, 0, error)
        self.assertEqual(self.server.requests, requests)
        self.assertGreater(json.loads(self.call('status').stdout)['pending_events'], 0)
        self.call('sync')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)

    @contextlib.contextmanager
    def database(self):
        with contextlib.closing(sqlite3.connect(self.state / 'state.sqlite3')) as connection:
            with connection:
                yield connection

    def test_cancel_during_first_ack_stops_before_next_event(self):
        self.run_offline()
        self.server.event_entered = threading.Event()
        self.server.event_release = threading.Event()
        process = subprocess.Popen([str(BINARY), 'sync', '--state', str(self.state)], env=self.env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            self.assertTrue(self.server.event_entered.wait(timeout=5))
            process.send_signal(signal.SIGTERM)
            time.sleep(.05)  # let the process signal handler run before sending the ACK
            self.server.event_release.set()
            _, error = process.communicate(timeout=5)
            self.assertEqual(process.returncode, 130, error)
            self.assertEqual(len(self.server.event_attempts), 1)
            self.assertGreater(json.loads(self.call('status').stdout)['pending_events'], 0)
        finally:
            self.server.event_release.set()
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_recovered_provider_error_is_success(self):
        self.run_offline(env=dict(self.env, FIXTURE_RECOVERED_ERROR='1'))
        self.assertEqual(json.loads(self.call('status').stdout)['sessions'][0]['state'], 'completed')

    def test_redacted_title_limit_is_checked_before_create(self):
        self.call('run', '--codex', str(self.codex), '--project', str(self.root),
                  '--prompt-file', str(self.prompt), '--title', 'x' * 196 + 'abcd', '--offline',
                  env=dict(self.env, FIXTURE_TOKEN='abcd'), expected=1)
        self.assertEqual(json.loads(self.call('status').stdout)['sessions'], [])

    def test_web_archive_survives_sync_without_polling_or_session_receipt(self):
        task_id = 'a' * 32
        self.call('run', '--codex', str(self.codex), '--project', str(self.root),
                  '--prompt-file', str(self.prompt), '--title', 'Durable archive', '--offline',
                  '--archive-task', task_id)
        self.call('sync')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
        path = Path(__file__).resolve().parents[3] / 'utils/agenthub_web.py'
        spec = importlib.util.spec_from_file_location('agenthub_web', path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        tasks = module.Tasks(self.state, BINARY, [self.root], environment=self.env)
        try:
            with tasks.db:
                tasks.db.execute('INSERT INTO tasks(id,title,project,state,created_at) VALUES (?,?,?,?,?)',
                                 (task_id, 'Durable archive', str(self.root), 'interrupted', time.time()))
            history = tasks.events(task_id, 0)['items']
            self.assertEqual(history[1]['payload']['text'], self.prompt.read_text())
            self.assertEqual(history[-1]['payload']['state'], 'completed')
            self.assertTrue(tasks.task(task_id)['session'])
        finally:
            tasks.close()

    def test_status_counts_missing_terminal(self):
        self.run_offline()
        with self.database() as db:
            db.execute('DELETE FROM events')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 1)

    def test_full_queue_does_not_block_earlier_terminal(self):
        self.run_offline()
        self.run_offline()
        with self.database() as db:
            sessions = [row[0] for row in db.execute('SELECT id FROM sessions ORDER BY rowid')]
            db.execute('DELETE FROM events')
            db.execute('UPDATE sessions SET next_sequence=1')
            db.executemany('INSERT INTO events VALUES (?,?,?,?,?)',
                           [(sessions[1], i + 1, f'{i:032x}', 'status', '{}') for i in range(10000)])
            db.execute('UPDATE sessions SET next_sequence=10001 WHERE id=?', (sessions[1],))
        self.call('sync')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
        self.assertEqual(self.server.events[(sessions[0], 1)]['payload']['state'], 'completed')

    def test_registration_recovers_lost_revocation_response(self):
        with self.database() as db:
            db.execute("DELETE FROM config WHERE key IN ('device', 'device_token')")
        self.server.drop_registration = True
        self.call('register', '--name', 'Fixture', '--codex', str(self.codex), expected=1)
        self.server.drop_revocation = True
        self.call('register', '--name', 'Fixture', '--codex', str(self.codex), expected=1)
        self.call('register', '--name', 'Fixture', '--codex', str(self.codex))
        self.assertEqual(len(self.server.devices), 2)  # original device plus recovered registration

    def test_capture_offline_and_replay_lost_ack(self):
        self.run_offline()
        pending = json.loads(self.call('status').stdout)['pending_events']
        self.assertGreater(pending, 0)
        with self.database() as db:
            raw = ' '.join(row[0] for row in db.execute('SELECT payload FROM events'))
        self.assertNotIn('PRIVATE_REASONING_MARKER', raw)
        self.assertNotIn('fixture-sensitive-credential', raw)
        self.assertNotIn('sensitive-field-value', raw)
        self.server.drop_event = True
        self.call('sync', expected=1)
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], pending)
        self.call('sync')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
        before = dict(self.server.events)
        self.call('sync')
        self.assertEqual(self.server.events, before)
        sequences = sorted(sequence for _, sequence in self.server.events)
        self.assertEqual(sequences, list(range(1, len(sequences) + 1)))
        self.assertEqual(list(self.server.events.values())[-1]['payload']['state'], 'completed')
        self.assertEqual((self.state.stat().st_mode & 0o777), 0o700)
        self.assertEqual(((self.state / 'state.sqlite3').stat().st_mode & 0o777), 0o600)

    def test_oversized_event_is_preserved_as_utf8_chunks(self):
        self.run_offline(env=dict(self.env, FIXTURE_LONG='1'))
        self.call('sync')
        fragments = [event['payload'] for event in self.server.events.values() if 'json_fragment' in event['payload']]
        self.assertGreater(len(fragments), 1)
        reconstructed = json.loads(''.join(row['json_fragment'] for row in sorted(fragments, key=lambda row: row['part'])))
        self.assertEqual(reconstructed['event']['item']['text'], 'Result [redacted]' + 'Я' * 18000)
        self.assertTrue(all(len(json.dumps(event['payload'], ensure_ascii=False).encode()) <= 16384 for event in self.server.events.values()))

    def test_refresh_rotation_and_uncertain_outcome(self):
        self.run_offline()
        with self.database() as db:
            db.execute("UPDATE config SET value='expired' WHERE key='access'")
        self.call('sync')
        self.assertEqual(self.server.refresh_calls, 1)
        self.run_offline()
        with self.database() as db:
            db.execute("UPDATE config SET value='expired-again' WHERE key='access'")
        self.server.drop_refresh = True
        self.call('sync', expected=1)
        self.call('sync', expected=1)
        self.assertEqual(self.server.refresh_calls, 2)
        self.call('login', '--server', f'http://127.0.0.1:{self.server.server_port}', '--email', 'test@example.com', stdin='password\n')
        self.call('sync')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)

    def test_revocation_keeps_pending_events(self):
        self.run_offline()
        self.server.revoked = True
        self.call('sync', expected=1)
        self.assertGreater(json.loads(self.call('status').stdout)['pending_events'], 0)
        self.assertEqual(self.server.events, {})

    def test_registration_recovers_lost_token_response(self):
        with self.database() as db:
            db.execute("DELETE FROM config WHERE key IN ('device', 'device_token')")
        self.server.devices.clear()
        self.server.drop_registration = True
        self.call('register', '--name', 'Linux fixture', '--codex', str(self.codex), expected=1)
        old = set(self.server.devices)
        self.call('register', '--name', 'Linux fixture', '--codex', str(self.codex))
        self.assertEqual(len(self.server.devices), 1)
        self.assertTrue(old.isdisjoint(self.server.devices))

    def test_cancel_stops_child_and_keeps_captured_events(self):
        process = subprocess.Popen([str(BINARY), 'run', '--state', str(self.state), '--codex', str(self.codex),
                                    '--project', str(self.root), '--prompt-file', str(self.prompt),
                                    '--title', 'Cancellation', '--offline'], env=dict(self.env, FIXTURE_SLOW='1'),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                with self.database() as db:
                    count = db.execute('SELECT count(*) FROM events').fetchone()[0]
                if count >= 3:
                    break
                time.sleep(.02)
            process.send_signal(signal.SIGTERM)
            _, error = process.communicate(timeout=6)
            self.assertEqual(process.returncode, 130, error)
            status = json.loads(self.call('status').stdout)
            self.assertEqual(status['sessions'][0]['state'], 'cancelled')
            self.call('sync')
            self.assertEqual(list(self.server.events.values())[-1]['payload']['state'], 'cancelled')
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_cancel_while_provider_does_not_read_prompt(self):
        self.prompt.write_text('x' * 60000)
        record = self.root / 'started'
        process = subprocess.Popen([str(BINARY), 'run', '--state', str(self.state), '--codex', str(self.codex),
                                    '--project', str(self.root), '--prompt-file', str(self.prompt),
                                    '--title', 'Blocked stdin', '--offline'],
                                   env=dict(self.env, FIXTURE_NO_READ='1', FIXTURE_RECORD=str(record)),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 5
            while not record.exists() and time.monotonic() < deadline:
                time.sleep(.02)
            self.assertTrue(record.exists())
            process.send_signal(signal.SIGTERM)
            _, error = process.communicate(timeout=6)
            self.assertEqual(process.returncode, 130, error)
            self.assertEqual(json.loads(self.call('status').stdout)['sessions'][0]['state'], 'cancelled')
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_version_gate_and_server_binding(self):
        self.call('probe', '--codex', str(self.codex), expected=1, env=dict(self.env, FIXTURE_VERSION='codex-cli 0.1.0'))
        capabilities = json.loads(self.call('probe', '--codex', str(self.codex)).stdout)
        self.assertFalse(capabilities['resume'])
        self.assertFalse(capabilities['interactive_input'])
        self.call('login', '--server', 'http://example.com', '--email', 'other', stdin='secret\n', expected=1)
        self.call('login', '--server', 'http://127.0.0.1:1', '--email', 'other', stdin='secret\n', expected=1)

    @contextlib.contextmanager
    def https_server(self):
        ca = self.root / 'ca.pem'
        ca_key = self.root / 'ca.key'
        certificate = self.root / 'localhost.pem'
        key = self.root / 'localhost.key'
        csr = self.root / 'localhost.csr'
        extensions = self.root / 'localhost.ext'
        extensions.write_text('basicConstraints=critical,CA:FALSE\n'
                              'keyUsage=critical,digitalSignature,keyEncipherment\n'
                              'extendedKeyUsage=serverAuth\nsubjectAltName=DNS:localhost\n')
        commands = [
            ['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
             '-keyout', str(ca_key), '-out', str(ca), '-days', '1',
             '-subj', '/CN=Athena test CA', '-addext', 'basicConstraints=critical,CA:TRUE',
             '-addext', 'keyUsage=critical,keyCertSign,cRLSign'],
            ['openssl', 'req', '-new', '-newkey', 'rsa:2048', '-nodes',
             '-keyout', str(key), '-out', str(csr), '-subj', '/CN=localhost'],
            ['openssl', 'x509', '-req', '-in', str(csr), '-CA', str(ca),
             '-CAkey', str(ca_key), '-CAcreateserial', '-out', str(certificate),
             '-days', '1', '-extfile', str(extensions)],
        ]
        for command in commands:
            subprocess.run(command, check=True, capture_output=True, timeout=10)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(certificate, key)
        server = Server()
        server.socket = context.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server, ca
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)

    def test_https_custom_ca_survives_restart_and_refresh(self):
        with self.https_server() as (server, certificate):
            self.state = self.root / 'https-state'
            origin = f'https://localhost:{server.server_port}'
            self.call('login', '--server', origin, '--email', 'test@example.com',
                      '--ca-file', str(certificate), stdin='password\n')
            self.call('register', '--name', 'TLS fixture', '--codex', str(self.codex))
            self.run_offline()
            server.access += '-expired'
            self.call('sync')
            self.assertEqual(server.refresh_calls, 1)
            self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
            self.assertEqual(list(server.events.values())[-1]['payload']['state'], 'completed')

    def test_https_rejects_untrusted_certificate_before_sending_password(self):
        with self.https_server() as (server, _):
            self.state = self.root / 'untrusted-state'
            result = self.call('login', '--server', f'https://localhost:{server.server_port}',
                               '--email', 'test@example.com', stdin='password\n', expected=1)
            self.assertIn('TLS certificate verification failed', result.stderr)
            self.assertEqual(server.requests, [])

    def test_https_custom_ca_does_not_bypass_hostname_check(self):
        with self.https_server() as (server, certificate):
            self.state = self.root / 'wrong-host-state'
            result = self.call('login', '--server', f'https://127.0.0.1:{server.server_port}',
                               '--email', 'test@example.com', '--ca-file', str(certificate),
                               stdin='password\n', expected=1)
            self.assertIn('TLS certificate verification failed', result.stderr)
            self.assertEqual(server.requests, [])

    def test_https_ca_failure_preserves_queue_and_login_settings(self):
        with self.https_server() as (server, certificate):
            self.state = self.root / 'recoverable-tls-state'
            origin = f'https://localhost:{server.server_port}'
            self.call('login', '--server', origin, '--email', 'test@example.com',
                      '--ca-file', str(certificate), stdin='password\n')
            self.call('register', '--name', 'TLS fixture', '--codex', str(self.codex))
            self.run_offline()
            pending = json.loads(self.call('status').stdout)['pending_events']
            bad_ca = self.root / 'invalid-ca.pem'
            bad_ca.write_text('not a certificate')
            self.call('login', '--server', origin, '--email', 'test@example.com',
                      '--ca-file', str(bad_ca), stdin='password\n', expected=1)
            self.call('sync')
            self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
            self.run_offline()
            saved = certificate.read_bytes()
            certificate.write_text('not a certificate')
            received = list(server.requests)
            result = self.call('watch', expected=1)
            self.assertIn('TLS certificate verification failed', result.stderr)
            self.assertEqual(server.requests, received)
            self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], pending)
            certificate.write_bytes(saved)
            self.call('sync')
            self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)

    def test_private_state_permissions_and_single_process_lock(self):
        self.state.chmod(0o755)
        self.call('status', expected=1)
        self.state.chmod(0o700)
        database = self.state / 'state.sqlite3'
        database.chmod(0o644)
        self.call('status', expected=1)
        database.chmod(0o600)
        process = subprocess.Popen([str(BINARY), 'watch', '--state', str(self.state)], env=self.env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            time.sleep(.15)
            self.call('status', expected=1)
            process.send_signal(signal.SIGTERM)
            _, error = process.communicate(timeout=4)
            self.assertEqual(process.returncode, 0, error)
            self.call('status')
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_crash_recovery_and_queue_limit(self):
        self.run_offline()
        with self.database() as db:
            session = db.execute('SELECT id FROM sessions').fetchone()[0]
            db.execute("UPDATE sessions SET state='running'")
        self.assertEqual(json.loads(self.call('status').stdout)['sessions'][0]['state'], 'interrupted')
        self.call('sync')
        self.assertEqual(list(self.server.events.values())[-1]['payload']['state'], 'interrupted')
        with self.database() as db:
            db.executemany('INSERT INTO events(session,sequence,id,kind,payload) VALUES (?,?,?,?,?)',
                           [(session, 100 + i, str(i), 'status', '{}') for i in range(10000)])
        record = self.root / 'started'
        self.run_offline(expected=1, env=dict(self.env, FIXTURE_RECORD=str(record)))
        self.assertFalse(record.exists(), 'provider was launched with a full offline queue')
        self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 10001)

    def test_web_console_launches_and_stops_real_daemon(self):
        path = Path(__file__).resolve().parents[3] / 'utils/agenthub_web.py'
        spec = importlib.util.spec_from_file_location('agenthub_web', path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        server = module.ControlServer(self.state, BINARY, [self.root], port=0,
                                      codex=str(self.codex), environment=self.env)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        def request(path, body=None):
            data = json.dumps(body).encode() if body is not None else None
            with urlopen(Request(server.origin + '/api/local/' + path, data=data, headers={
                'Authorization': 'Bearer ' + server.token, 'Origin': server.origin,
                'Content-Type': 'application/json'}), timeout=4) as reply:
                return json.load(reply)
        def wait(task_id, condition):
            deadline = time.monotonic() + 7
            while time.monotonic() < deadline:
                task = next(row for row in request('tasks')['items'] if row['id'] == task_id)
                if condition(task):
                    return task
                time.sleep(.02)
            self.fail('web task did not reach expected state')
        try:
            profile_home = self.root / 'codex-home'
            profile_home.mkdir()
            (profile_home / 'config.toml').write_text('[mcp_servers.fixture]\ncommand="/nonexistent-fixture"\n')
            arguments_file = self.root / 'received-arguments.json'
            server.tasks.environment = dict(self.env, HOME=str(self.root), CODEX_HOME=str(profile_home),
                                            FIXTURE_MODEL='fixture-model', FIXTURE_EXPECT_MCP='fixture',
                                            FIXTURE_ARGUMENTS=str(arguments_file))
            profile = request('profiles', {'name': 'Reviewer', 'model': 'fixture-model', 'disabled_mcp': ['fixture']})
            task = request('tasks', {'prompt': 'Inspect this fixture', 'project': str(self.root),
                                     'profile_id': profile['id'], 'profile_version': profile['version']})
            wait(task['id'], lambda row: row['state'] == 'completed')
            arguments = json.loads(arguments_file.read_text())
            self.assertEqual(arguments[arguments.index('--model') + 1], 'fixture-model')
            self.assertIn('mcp_servers.fixture.enabled=false', arguments)
            self.assertEqual(task['run_profile']['sandbox'], 'read-only')
            history = request(f"tasks/{task['id']}/events")['items']
            self.assertEqual(history[1]['payload']['text'], 'Inspect this fixture')
            self.assertTrue(any(event['kind'] == 'usage' for event in history))
            self.assertNotIn('PRIVATE_REASONING_MARKER', json.dumps(history))
            self.assertNotIn(self.env['FIXTURE_API_KEY'], json.dumps(history))
            diagnostics = f"tasks/{task['id']}/diagnostics"
            before = request(diagnostics)
            self.assertEqual(before['delivery']['pending'], len(history))
            self.assertIsNone(before['delivery']['max_ack_ms'])
            self.assertEqual((before['input_tokens'], before['output_tokens']), (10, 5))
            self.assertNotIn('Inspect this fixture', json.dumps(before))
            self.assertNotIn(self.env['FIXTURE_API_KEY'], json.dumps(before))
            self.server.unavailable = True
            self.call('sync', expected=1)
            self.assertEqual(request(diagnostics)['delivery'], before['delivery'])
            self.server.unavailable = False
            self.call('sync')
            self.assertEqual(json.loads(self.call('status').stdout)['pending_events'], 0)
            synced = request(f"tasks/{task['id']}/events")['items']
            self.assertEqual(synced[:-1], history)
            self.assertEqual(synced[-1]['payload']['state'], 'completed')
            after = request(diagnostics)
            self.assertEqual(after['delivery']['acknowledged'], len(synced))
            self.assertEqual(after['delivery']['pending'], 0)
            self.assertGreaterEqual(after['delivery']['max_ack_ms'], 0)
            self.assertEqual(after['recent_events'][-1]['id'], synced[-1]['id'])
            self.call('sync')
            self.assertEqual(request(diagnostics), after)
            server.tasks.environment = dict(self.env, FIXTURE_SLOW='1')
            task = request('tasks', {'prompt': 'Wait for cancellation', 'project': str(self.root)})
            wait(task['id'], lambda row: bool(row['session']))
            request(f"tasks/{task['id']}/stop", {})
            wait(task['id'], lambda row: row['state'] == 'cancelled')
            self.assertEqual(json.loads(self.call('status').stdout)['sessions'][-1]['state'], 'cancelled')
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)


if __name__ == '__main__':
    unittest.main(verbosity=2)
