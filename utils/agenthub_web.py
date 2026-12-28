#!/usr/bin/env python3
"""Loopback web console for the existing C++ athena-agentd, standard library only."""
import argparse
from contextlib import closing
import ctypes
import fcntl
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import secrets
import signal
import sqlite3
import stat
import subprocess
import sys
import threading
import time
from urllib.parse import parse_qs, urlsplit
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parent))
from agenthub_profiles import DEFAULT_PROFILE, configuration_snapshot, inventory, settings

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'services/gateway/web'
ACTIVE = ('starting', 'running', 'stopping')


class Rejected(Exception):
    def __init__(self, status, message):
        self.status, self.message = status, message


def private_directory(path):
    path.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = path.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o077:
        raise ValueError('State directories must belong to this user with mode 0700')


def private_file(path):
    fd = os.open(path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
    info = os.fstat(fd)
    if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o077 or info.st_nlink != 1:
        os.close(fd)
        raise ValueError('State files must belong to this user with mode 0600')
    return fd


class Tasks:
    def __init__(self, state, binary, roots, codex='codex', environment=None):
        self.state = Path(state).absolute()
        self.binary = Path(binary).resolve(strict=True)
        self.roots = [Path(root).resolve(strict=True) for root in roots]
        if not self.roots or any(not root.is_dir() for root in self.roots):
            raise ValueError('Provide at least one project directory')
        self.codex, self.environment = str(codex), environment
        private_directory(self.state)
        self.directory = self.state / 'web'
        private_directory(self.directory)
        self.lock = private_file(self.directory / 'lock')
        try:
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            os.close(self.lock)
            raise ValueError('Another web console is using this state directory') from None
        self.guard = threading.RLock()
        self.process = None
        self.process_task = None
        self.worker = None
        self.closed = False
        path = self.directory / 'tasks.sqlite3'
        os.close(private_file(path))
        self.db = sqlite3.connect(path, check_same_thread=False)
        self.db.row_factory = sqlite3.Row
        self.db.executescript('''
            PRAGMA synchronous=FULL;
            CREATE TABLE IF NOT EXISTS tasks(
                id TEXT PRIMARY KEY, title TEXT NOT NULL, project TEXT NOT NULL,
                state TEXT NOT NULL, session TEXT, created_at REAL NOT NULL,
                finished_at REAL, error TEXT NOT NULL DEFAULT '');
            CREATE TABLE IF NOT EXISTS task_configuration(
                task TEXT PRIMARY KEY REFERENCES tasks(id), snapshot TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS events(
                task TEXT NOT NULL, sequence INTEGER NOT NULL, id TEXT NOT NULL,
                kind TEXT NOT NULL, payload TEXT NOT NULL, PRIMARY KEY(task,sequence));
            CREATE TABLE IF NOT EXISTS requests(id TEXT PRIMARY KEY,digest TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS profiles(id TEXT PRIMARY KEY,name TEXT NOT NULL,
                model TEXT NOT NULL,disabled_mcp TEXT NOT NULL,version INTEGER NOT NULL);
            UPDATE tasks SET state='interrupted', error='Console stopped unexpectedly. Start a new task.'
                WHERE state IN ('starting','running','stopping');
        ''')
        columns = {row[1] for row in self.db.execute('PRAGMA table_info(tasks)')}
        if 'started_at' not in columns:
            self.db.execute('ALTER TABLE tasks ADD COLUMN started_at REAL')
        if 'run_profile' not in columns:
            self.db.execute("ALTER TABLE tasks ADD COLUMN run_profile TEXT NOT NULL DEFAULT '{}'")
        with self.db:
            self.db.execute('INSERT OR IGNORE INTO profiles VALUES (?,?,?,?,?)', (DEFAULT_PROFILE, 'Codex', '', '[]', 1))
        # Raw prompts are needed only until the child reads them. Never replay a
        # prompt after a crash: a model may already have performed the task.
        for prompt in self.directory.glob('*.prompt'):
            prompt.unlink()

    def rows(self):
        with self.guard:
            return [self.task_value(row) for row in self.db.execute('SELECT * FROM tasks ORDER BY created_at DESC LIMIT 200')]

    @staticmethod
    def task_value(row):
        result = dict(row)
        result['run_profile'] = json.loads(result['run_profile'])
        return result

    def task(self, task_id):
        row = self.db.execute('SELECT * FROM tasks WHERE id=?', (task_id,)).fetchone()
        if row is None:
            raise Rejected(404, 'Task not found')
        return self.task_value(row)

    def profiles(self):
        with self.guard:
            return [{**dict(row), 'disabled_mcp': json.loads(row['disabled_mcp'])} for row in self.db.execute('SELECT * FROM profiles ORDER BY rowid')]

    def save_profile(self, body):
        if not isinstance(body, dict) or set(body) - {'id', 'name', 'model', 'disabled_mcp', 'version'}:
            raise Rejected(400, 'Unsupported profile fields')
        name = body.get('name')
        if not isinstance(name, str) or not name.strip() or len(name.encode()) > 100:
            raise Rejected(400, 'Invalid profile name')
        value = settings(body)
        profile_id = body.get('id', uuid.uuid4().hex)
        if not isinstance(profile_id, str) or not re.fullmatch('[0-9a-f]{32}', profile_id):
            raise Rejected(400, 'Invalid profile ID')
        with self.guard:
            previous = self.db.execute('SELECT version FROM profiles WHERE id=?', (profile_id,)).fetchone()
            if previous is None and 'version' in body:
                raise Rejected(409, 'Profile was deleted. Reload before saving.')
            if previous is not None and (type(body.get('version')) is not int or body['version'] != previous[0]):
                raise Rejected(409, 'Profile changed. Reload before saving.')
            if previous is None and len(self.profiles()) >= 30:
                raise Rejected(507, 'Profile limit reached')
            version = previous[0] + 1 if previous else 1
            with self.db:
                self.db.execute('INSERT INTO profiles VALUES (?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET name=excluded.name,model=excluded.model,disabled_mcp=excluded.disabled_mcp,version=excluded.version',
                                (profile_id, name.strip(), value['model'], json.dumps(value['disabled_mcp']), version))
            return {**value, 'id': profile_id, 'name': name.strip(), 'version': version}, bool(previous)

    def project(self, value):
        try:
            project = Path(value).resolve(strict=True)
            if not project.is_dir() or not any(project.is_relative_to(root) for root in self.roots):
                raise ValueError()
            return project
        except (TypeError, ValueError, OSError):
            raise Rejected(400, 'Choose a project inside an allowed directory') from None

    def delete_profile(self, profile_id, body):
        if profile_id == DEFAULT_PROFILE:
            raise Rejected(400, 'The default profile cannot be deleted')
        if not isinstance(body, dict) or set(body) != {'version'} or type(body['version']) is not int:
            raise Rejected(400, 'Profile version is required')
        with self.guard:
            previous = self.db.execute('SELECT version FROM profiles WHERE id=?', (profile_id,)).fetchone()
            if previous and previous[0] != body['version']:
                raise Rejected(409, 'Profile changed. Reload before deleting.')
            with self.db:
                self.db.execute('DELETE FROM profiles WHERE id=?', (profile_id,))
        return {'deleted': profile_id}

    def catalog(self, project):
        return inventory(self.project(project), self.roots, self.environment)

    def start(self, body):
        if not isinstance(body, dict) or set(body) - {'id', 'prompt', 'title', 'project', 'profile_id', 'profile_version'}:
            raise Rejected(400, 'Unsupported task fields')
        prompt, project, title = body.get('prompt'), body.get('project'), body.get('title', 'Codex task')
        if not isinstance(prompt, str) or not prompt.strip() or len(prompt.encode('utf-8')) > 65536:
            raise Rejected(400, 'Prompt must contain 1–65536 UTF-8 bytes')
        if not isinstance(title, str) or not title.strip() or len(title.encode('utf-8')) > 200:
            raise Rejected(400, 'Title must contain 1–200 UTF-8 bytes')
        project = self.project(project)
        task_id = body.get('id', uuid.uuid4().hex)
        if not isinstance(task_id, str) or not re.fullmatch('[0-9a-f]{32}', task_id):
            raise Rejected(400, 'Invalid task ID')
        intent = [prompt, title.strip(), str(project)]
        if ('profile_id' in body) != ('profile_version' in body):
            raise Rejected(400, 'Profile ID and version are required together')
        if 'profile_id' in body:
            if not isinstance(body['profile_id'], str) or type(body.get('profile_version')) is not int:
                raise Rejected(400, 'Profile ID and version are required')
            intent.extend([body['profile_id'], body['profile_version']])
        digest = hashlib.sha256(json.dumps(intent).encode()).hexdigest()
        with self.guard:
            previous = self.db.execute('SELECT digest FROM requests WHERE id=?', (task_id,)).fetchone()
            if previous is not None:
                if previous[0] != digest:
                    raise Rejected(409, 'Task ID already belongs to another request')
                return self.task(task_id)
            if self.closed or any(row['state'] in ACTIVE for row in self.rows()):
                raise Rejected(409, 'Another task is running. Stop it or wait for completion.')
            if self.db.execute('SELECT count(*) FROM tasks').fetchone()[0] >= 200:
                raise Rejected(507, 'Local history has reached 200 tasks. Use another state directory.')
            profile = next((row for row in self.profiles() if row['id'] == body.get('profile_id', DEFAULT_PROFILE)), None)
            if profile is None or ('profile_id' in body and profile['version'] != body['profile_version']):
                raise Rejected(409, 'Profile changed or was not found. Reload before starting.')
            catalog = self.catalog(project)
            if profile['disabled_mcp']:
                known = {row['name'] for row in catalog['mcp'] if row['controllable']}
                if catalog['warnings'] or not set(profile['disabled_mcp']).issubset(known):
                    raise Rejected(409, 'MCP configuration changed. Review this profile before starting.')
            run_profile = {**profile, 'provider': 'codex', 'sandbox': 'read-only', 'subagents': False}
            configuration = configuration_snapshot(catalog, prompt, profile)
            path = self.directory / (task_id + '.prompt')
            with os.fdopen(private_file(path), 'w') as file:
                file.write(prompt)
            try:
                with self.db:
                    self.db.execute('INSERT INTO tasks(id,title,project,state,created_at,run_profile) VALUES (?,?,?,?,?,?)',
                                    (task_id, title.strip(), str(project), 'starting', time.time(), json.dumps(run_profile)))
                    self.db.execute('INSERT INTO task_configuration(task,snapshot) VALUES (?,?)',
                                    (task_id, json.dumps(configuration)))
                    self.db.execute('INSERT INTO requests VALUES (?,?)', (task_id, digest))
                self.worker = threading.Thread(target=self.execute, args=(task_id, path), daemon=True)
                self.worker.start()
            except Exception:
                path.unlink(missing_ok=True)
                with self.db:
                    self.db.execute("UPDATE tasks SET state='failed',error='Could not start task worker' WHERE id=?", (task_id,))
                raise
            return self.task(task_id)

    def configuration(self, task_id):
        with self.guard:
            self.task(task_id)
            row = self.db.execute('SELECT snapshot FROM task_configuration WHERE task=?', (task_id,)).fetchone()
            return {'snapshot': json.loads(row[0]) if row else None}

    def diagnostics(self, task_id):
        """Only explicitly selected operational fields may leave this endpoint."""
        with self.guard:
            self.snapshot(task_id)
            task = self.task(task_id)
            active, failed, completed = self.db.execute("""
                SELECT count(*) FILTER (WHERE state IN ('running','stopping')),
                       count(*) FILTER (WHERE state='failed'),
                       count(*) FILTER (WHERE state='completed') FROM tasks
            """).fetchone()
            total = failed + completed
            started, finished = task['started_at'], task['finished_at']

            def identifier(value):
                return value if isinstance(value, str) and re.fullmatch('[0-9a-f]{32}', value) else None

            def elapsed(begin, end):
                return round((end - begin) * 1000) if begin is not None and end is not None and end >= begin else None

            count = self.db.execute('SELECT count(*) FROM events WHERE task=?', (task_id,)).fetchone()[0]
            recent = self.db.execute(
                'SELECT sequence,id FROM events WHERE task=? ORDER BY sequence DESC LIMIT 50', (task_id,)
            ).fetchall()
            usage = self.db.execute("""
                SELECT json_extract(payload,'$.event.usage.input_tokens'),
                       json_extract(payload,'$.event.usage.output_tokens')
                FROM events WHERE task=? AND kind='usage' AND json_valid(payload)
            """, (task_id,))
            tokens = [(a, b) for a, b in usage if type(a) is int and type(b) is int and min(a, b) >= 0]
            session = identifier(task['session'])
            return {
                'schema': 1, 'task_id': task_id, 'request_id': task_id,
                'attempt': 1 if started is not None or session else None,
                'session_id': session, 'state': task['state'],
                'queue_ms': elapsed(task['created_at'], started),
                'runtime_ms': elapsed(started, finished),
                'event_count': count,
                'recent_events': [{'sequence': row[0], 'id': identifier(row[1])} for row in reversed(recent)
                                  if type(row[0]) is int and row[0] > 0],
                'delivery': self.delivery(task_id, session, recent[0][0] if recent else 0),
                'input_tokens': sum(a for a, _ in tokens) if tokens else None,
                'output_tokens': sum(b for _, b in tokens) if tokens else None,
                'console': {'active_workers': active, 'failed': failed, 'completed': completed,
                            'failure_rate': failed / total if total else None},
            }

    def delivery(self, task_id, session, through):
        if not session:
            return None
        uri = self.daemon_uri()
        if not uri:
            return None
        with closing(sqlite3.connect(uri, uri=True, timeout=1)) as source:
            if not source.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='event_delivery'").fetchone():
                return None
            tracked, acked, maximum = source.execute("""
                SELECT count(*), count(d.acked_ms),
                       max(CASE WHEN d.acked_ms >= d.queued_ms THEN d.acked_ms - d.queued_ms END)
                FROM event_delivery AS d JOIN archived_sessions AS a ON a.session=d.session
                WHERE a.task=? AND d.session=? AND d.sequence<=?
            """, (task_id, session, through)).fetchone()
            if not tracked:
                return None
            return {'tracked': tracked, 'acknowledged': acked, 'pending': tracked - acked,
                    'max_ack_ms': maximum}

    def daemon_uri(self):
        path = self.state / 'state.sqlite3'
        if not path.exists():
            return
        # Never read credentials or create/recover daemon state behind its lock.
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o077:
            raise Rejected(503, 'Daemon state must be a private regular file')
        return path.as_uri() + '?mode=ro'

    def snapshot(self, task_id):
        task = self.task(task_id)
        uri = self.daemon_uri()
        if not uri:
            return
        after = self.db.execute('SELECT coalesce(max(sequence),0) FROM events WHERE task=?', (task_id,)).fetchone()[0]
        with closing(sqlite3.connect(uri, uri=True, timeout=1)) as source:
            durable = source.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='archived_sessions'").fetchone()
            session = source.execute('SELECT session FROM archived_sessions WHERE task=?', (task_id,)).fetchone() if durable else None
            if session and not task['session']:
                with self.db:
                    self.db.execute('UPDATE tasks SET session=? WHERE id=?', (session[0], task_id))
            table = 'event_history' if session else 'events'
            rows = source.execute(f'SELECT sequence,id,kind,payload FROM {table} WHERE session=? AND sequence>? ORDER BY sequence LIMIT 10000',
                                  (session[0] if session else task['session'], after)).fetchall()
        with self.db:
            self.db.executemany('INSERT OR IGNORE INTO events VALUES (?,?,?,?,?)', [(task_id, *row) for row in rows])

    def execute(self, task_id, prompt):
        process = None
        code = 1
        try:
            with self.guard:
                task = self.task(task_id)
                if task['state'] == 'cancelled':
                    return
                # A new interpreter sets PDEATHSIG before exec. preexec_fn is
                # unsafe in a threaded HTTP server, and shell execution is absent.
                command = [sys.executable, str(Path(__file__).resolve()), '--worker', str(os.getpid()),
                           str(self.binary), 'run', '--state', str(self.state), '--project', task['project'],
                           '--prompt-file', str(prompt), '--title', task['title'], '--codex', str(ROOT / 'utils/agenthub_codex.py'), '--offline', '--archive-task', task_id]
                environment = dict(os.environ if self.environment is None else self.environment,
                                   ATHENA_AGENT_CODEX=self.codex, ATHENA_AGENT_RUN_PROFILE=json.dumps(task['run_profile']))
                process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                           text=True, env=environment, start_new_session=True)
                self.process = process
                self.process_task = task_id
                with self.db:
                    self.db.execute("UPDATE tasks SET state='running',started_at=? WHERE id=?", (time.time(), task_id))
            with process.stdout:
                for line in process.stdout:
                    if re.fullmatch(r'Session [0-9a-f]{32}\n', line):
                        with self.guard, self.db:
                            self.db.execute('UPDATE tasks SET session=? WHERE id=?', (line.split()[1], task_id))
            code = process.wait()
        except (OSError, ValueError, UnicodeError, sqlite3.Error):
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        finally:
            with self.guard:
                task = self.task(task_id)
                state = 'cancelled' if task['state'] in ('stopping', 'cancelled') else 'completed' if code == 0 else 'failed'
                error = '' if state != 'failed' else 'Daemon failed. Check login, device registration, Codex version and queue capacity in the terminal.'
                try:
                    self.snapshot(task_id)
                except (sqlite3.Error, Rejected):
                    state, error = 'failed', 'Could not archive daemon events. The daemon queue is preserved.'
                with self.db:
                    self.db.execute('UPDATE tasks SET state=?,finished_at=?,error=? WHERE id=?', (state, time.time(), error, task_id))
                if self.process_task == task_id:
                    self.process = None
                    self.process_task = None
                prompt.unlink(missing_ok=True)

    def stop(self, task_id):
        with self.guard:
            task = self.task(task_id)
            if task['state'] in ACTIVE:
                process = self.process if self.process_task == task_id else None
                with self.db:
                    self.db.execute('UPDATE tasks SET state=? WHERE id=?', ('stopping' if process else 'cancelled', task_id))
                if process is not None:
                    try:
                        process.terminate()
                    except ProcessLookupError:
                        pass
            return self.task(task_id)

    def events(self, task_id, after):
        with self.guard:
            self.snapshot(task_id)
            rows = self.db.execute('SELECT * FROM events WHERE task=? AND sequence>? ORDER BY sequence LIMIT 50', (task_id, after)).fetchall()
            items = [{'id': row['id'], 'sequence': row['sequence'], 'kind': row['kind'], 'payload': json.loads(row['payload'])} for row in rows]
            return {'items': items, 'next_after': items[-1]['sequence'] if items else after}

    def close(self):
        with self.guard:
            self.closed = True
            for row in self.rows():
                if row['state'] in ACTIVE:
                    self.stop(row['id'])
            worker, process = self.worker, self.process
        if worker is not None:
            worker.join(timeout=10)
            if worker.is_alive() and process is not None:
                process.kill()
                worker.join()
        self.db.close()
        os.close(self.lock)


class ControlServer(ThreadingHTTPServer):
    daemon_threads = False

    def __init__(self, state, binary, roots, port=8765, codex='codex', environment=None):
        self.tasks = Tasks(state, binary, roots, codex, environment)
        self.token = secrets.token_urlsafe(32)
        try:
            super().__init__(('127.0.0.1', port), Handler)
        except Exception:
            self.tasks.close()
            raise
        self.origin = f'http://127.0.0.1:{self.server_port}'

    def server_close(self):
        super().server_close()
        self.tasks.close()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Do not log credentials, prompt bodies or session URLs.

    def setup(self):
        super().setup()
        self.connection.settimeout(3)

    def reply(self, status, value, content_type='application/json; charset=utf-8'):
        data = json.dumps(value, ensure_ascii=False).encode() if not isinstance(value, bytes) else value
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Cache-Control', 'no-store')
        self.send_header('X-Content-Type-Options', 'nosniff')
        self.send_header('Referrer-Policy', 'no-referrer')
        self.send_header('Content-Security-Policy', "default-src 'self'; base-uri 'none'; form-action 'self'; object-src 'none'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(data)

    def authenticate(self):
        bearer = self.headers.get('Authorization', '').removeprefix('Bearer ')
        if not secrets.compare_digest(bearer, self.server.token):
            raise Rejected(401, 'Open the access link printed by the local console')

    def handle_request(self, post=False):
        try:
            if self.headers.get('Host') != urlsplit(self.server.origin).netloc:
                raise Rejected(403, 'Invalid local host')
            origin = self.headers.get('Origin')
            if (post and origin != self.server.origin) or (origin and origin != self.server.origin) or self.headers.get('Sec-Fetch-Site') == 'cross-site':
                raise Rejected(403, 'Same-origin requests are required')
            url = urlsplit(self.path)
            assets = {'/': ('agents.html', 'text/html'), '/assets/agents.js': ('agents.js', 'text/javascript'),
                      '/assets/agents.css': ('agents.css', 'text/css')}
            if not post and url.path in assets:
                name, content_type = assets[url.path]
                return self.reply(200, (ASSETS / name).read_bytes(), content_type + '; charset=utf-8')
            self.authenticate()
            body = None
            if post:
                if self.headers.get('Content-Type', '').split(';')[0] != 'application/json' or self.headers.get('Transfer-Encoding'):
                    raise Rejected(400, 'JSON with a content length is required')
                length = int(self.headers.get('Content-Length', '-1'))
                if not 0 <= length <= 131072:
                    raise Rejected(413, 'Request body exceeds 128 KiB')
                body = json.loads(self.rfile.read(length))
            if post and url.path == '/api/local/connect':
                return self.reply(200, {'connected': True})
            if not post and url.path == '/api/local/config':
                return self.reply(200, {'project_roots': [str(root) for root in self.server.tasks.roots],
                                        'provider': 'codex', 'sandbox': 'read-only'})
            if url.path == '/api/local/profiles':
                if post:
                    profile, changed = self.server.tasks.save_profile(body)
                    return self.reply(200 if changed else 201, profile)
                return self.reply(200, {'items': self.server.tasks.profiles()})
            if not post and url.path == '/api/local/catalog':
                project = parse_qs(url.query).get('project', [str(self.server.tasks.roots[0])])[0]
                return self.reply(200, self.server.tasks.catalog(project))
            profile_delete = re.fullmatch(r'/api/local/profiles/([0-9a-f]{32})/delete', url.path)
            if post and profile_delete:
                return self.reply(200, self.server.tasks.delete_profile(profile_delete[1], body))
            if url.path == '/api/local/tasks':
                return self.reply(201, self.server.tasks.start(body)) if post else self.reply(200, {'items': self.server.tasks.rows()})
            match = re.fullmatch(r'/api/local/tasks/([0-9a-f]{32})/(stop|events|configuration|diagnostics)', url.path)
            if match and match[2] == 'diagnostics' and not post:
                return self.reply(200, self.server.tasks.diagnostics(match[1]))
            if match and match[2] == 'configuration' and not post:
                return self.reply(200, self.server.tasks.configuration(match[1]))
            if match and match[2] == 'stop' and post:
                return self.reply(200, self.server.tasks.stop(match[1]))
            if match and match[2] == 'events' and not post:
                after = int(parse_qs(url.query).get('after', ['0'])[0])
                if not 0 <= after <= 9000000000000000:
                    raise Rejected(400, 'Invalid event cursor')
                return self.reply(200, self.server.tasks.events(match[1], after))
            raise Rejected(404, 'Not found')
        except Rejected as error:
            self.reply(error.status, {'error': error.message})
        except (ValueError, TypeError, UnicodeError):
            self.reply(400, {'error': 'Invalid request'})
        except (OSError, sqlite3.Error):
            self.reply(503, {'error': 'Local state unavailable. Try again.'})

    def do_GET(self):
        self.handle_request()

    def do_POST(self):
        self.handle_request(post=True)


def main():
    if len(sys.argv) > 1 and sys.argv[1] == '--worker':
        parent = int(sys.argv[2])
        if ctypes.CDLL(None).prctl(1, signal.SIGTERM, 0, 0, 0) != 0 or os.getppid() != parent:
            return 125
        os.execv(sys.argv[3], sys.argv[3:])
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--state', type=Path, default=Path(os.getenv('XDG_STATE_HOME') or Path.home() / '.local/state') / 'athena/agentd')
    parser.add_argument('--agentd', type=Path, default=ROOT / 'cmake-build-release/services/agentd/athena-agentd')
    parser.add_argument('--codex', default='codex')
    parser.add_argument('--project-root', type=Path, action='append')
    parser.add_argument('--port', type=int, default=8765)
    args = parser.parse_args()
    server = ControlServer(args.state, args.agentd, args.project_root or [Path.cwd()], args.port, args.codex)
    def stop(*_):
        threading.Thread(target=server.shutdown, daemon=True).start()
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    print(f'AgentHub: {server.origin}/#token={server.token}', flush=True)
    try:
        server.serve_forever()
    finally:
        server.server_close()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
