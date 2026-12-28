"""Pinned Codex, local Responses fixture and a real stdio server. No model or account."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest

WRAPPER = Path(__file__).resolve().parents[3] / 'utils/agenthub_codex.py'
MCP = Path(__file__).resolve().parent / 'fixtures/local_mcp.py'


class Responses(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        if self.path != '/v1/responses' or len(self.server.requests) >= 2:
            self.send_error(400)
            return
        request = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        self.server.requests.append(request)
        self.send_response(200)
        self.send_header('Content-Type', 'text/event-stream')
        self.end_headers()
        response = {'id': f'resp_{len(self.server.requests)}'}
        self.emit('response.created', response=response)
        if self.server.invoke and len(self.server.requests) == 1:
            item = dict(type='function_call', id='fc_1', call_id='call_1',
                        namespace='mcp__fixture', name='sample', arguments='{}')
        else:
            item = dict(type='message', id='msg_1', role='assistant',
                        content=[dict(type='output_text', text='Done')])
        self.emit('response.output_item.done', item=item)
        self.emit('response.completed', response=response)

    def emit(self, kind, **fields):
        data = json.dumps(dict(type=kind, **fields))
        self.wfile.write(f'event: {kind}\ndata: {data}\n\n'.encode())


@unittest.skipUnless(shutil.which('codex'), 'requires native Codex')
class LocalCodex(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='athena-codex-')
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.env = dict(HOME=tmp.name, CODEX_HOME=tmp.name, PATH=os.environ['PATH'],
                        ATHENA_AGENT_CODEX=shutil.which('codex'))
        version = subprocess.check_output([WRAPPER, '--version'], cwd=self.path, env=self.env,
                                          text=True, timeout=5, stderr=subprocess.PIPE)
        if version.strip() != 'codex-cli 0.180.0':
            self.skipTest('requires codex-cli 0.180.0')
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Responses)
        self.addCleanup(self.server.server_close)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.shutdown)
        skill = self.path / '.agents/skills/athena-test'
        skill.mkdir(parents=True)
        (skill / 'SKILL.md').write_text(
            '---\nname: athena-test\ndescription: Local fixture\n---\nATHENA_SKILL_BODY\n')

    def execute(self, *, blocked=False, missing=False, deny=False, mention=True):
        self.server.requests = []
        self.server.invoke = not (blocked or missing)
        config = self.path / 'config.toml'
        executable = self.path / 'missing' if missing else sys.executable
        marker = self.path / 'server-started'
        args = [str(MCP), str(marker)] + (['--deny'] if deny else [])
        original = f'''model_provider="fixture"
[model_providers.fixture]
name="fixture"
base_url="http://127.0.0.1:{self.server.server_port}/v1"
wire_api="responses"
request_max_retries=0
stream_max_retries=0
[mcp_servers.fixture]
command={json.dumps(str(executable))}
args={json.dumps(args)}
startup_timeout_sec=3
[projects.{json.dumps(str(self.path))}]
trust_level="trusted"
'''
        if config.exists():
            self.assertEqual(config.read_text(), original)
        else:
            config.write_text(original)
        profile = dict(model='fixture-model', disabled_mcp=['fixture'] if blocked else [])
        result = subprocess.run(
            [WRAPPER, 'exec', '--json', '--ephemeral', '--skip-git-repo-check', '--disable', 'plugins',
             '--sandbox', 'read-only', '--no-subagents', '--cd', str(self.path), '-'],
            cwd=self.path, env=dict(self.env, ATHENA_AGENT_RUN_PROFILE=json.dumps(profile)),
            input='$athena-test' if mention else 'Simple task', text=True, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(config.read_text(), original)
        self.assertEqual(len(self.server.requests), 2 if self.server.invoke else 1)
        first = self.server.requests[0]
        self.assertEqual(first['model'], 'fixture-model')
        self.assertEqual('ATHENA_SKILL_BODY' in json.dumps(first['input']), mention)
        self.assertEqual(marker.exists(), self.server.invoke)
        namespaces = [t for t in first['tools'] if t.get('name') == 'mcp__fixture']
        self.assertEqual(bool(namespaces), self.server.invoke)
        events = [json.loads(line) for line in result.stdout.splitlines()]
        calls = [e['item'] for e in events if e['type'] == 'item.completed'
                 and e['item']['type'] == 'mcp_tool_call']
        if self.server.invoke:
            self.assertEqual([item['tool'] for item in calls], ['sample'])
            outputs = [i for i in self.server.requests[1]['input'] if i['type'] == 'function_call_output']
            self.assertIn('ATHENA_TOOL_DENIED' if deny else 'ATHENA_TOOL_RESULT', json.dumps(outputs))
        else:
            self.assertEqual(calls, [])

    def test_skill_and_tool_with_profile_isolation(self):
        self.execute(blocked=True, mention=False)
        self.execute(blocked=True)
        self.execute()

    def test_server_refusal(self):
        self.execute(deny=True)

    def test_server_unavailable(self):
        self.execute(missing=True)


if __name__ == '__main__':
    unittest.main(verbosity=2)
