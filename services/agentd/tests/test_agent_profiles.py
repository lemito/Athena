"""Public CLI acceptance of typed per-run configuration, without calling a model."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
WRAPPER = ROOT / 'utils/agenthub_codex.py'


class RunProfile(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='athena-profile-')
        self.root = Path(self.temp.name)
        self.binary = self.root / 'codex-fixture'
        self.binary.write_text('#!' + sys.executable + '\n' + '''
import json, sys
if sys.argv[1:] == ['--version']:
    print('codex-cli 0.180.0')
else:
    print(json.dumps({'args':sys.argv[1:], 'input':sys.stdin.read()}))
''')
        self.binary.chmod(0o700)
        self.base = ['exec', '--json', '--sandbox', 'read-only', '--no-subagents', '--cd', str(self.root), '-']
        self.restrictions = ['--disable', 'multi_agent', '--disable', 'multi_agent_v2']

    def tearDown(self):
        self.temp.cleanup()

    def call(self, profile, args=None):
        return subprocess.run([sys.executable, str(WRAPPER), *(self.base if args is None else args)],
                              env=dict(os.environ, ATHENA_AGENT_CODEX=str(self.binary), ATHENA_AGENT_RUN_PROFILE=json.dumps(profile)),
                              input='Original task', text=True, capture_output=True, timeout=4)

    def test_model_and_mcp_restriction_reach_native_cli(self):
        reply = self.call({'model': 'fixture-model', 'disabled_mcp': ['fixture']})
        self.assertEqual(reply.returncode, 0, reply.stderr)
        received = json.loads(reply.stdout)
        self.assertEqual(received['args'], self.base[:-1] + ['--model', 'fixture-model', '-c', 'mcp_servers.fixture.enabled=false', *self.restrictions, '-'])
        self.assertEqual(received['input'], 'Original task')

    def test_default_profile_keeps_sandbox_and_blocks_native_subagents(self):
        reply = self.call({})
        self.assertEqual(reply.returncode, 0, reply.stderr)
        self.assertEqual(json.loads(reply.stdout)['args'], self.base[:-1] + self.restrictions + ['-'])
        self.assertEqual(self.call({}, ['--version']).stdout.strip(), 'codex-cli 0.180.0')

    def test_rejects_raw_config_or_flag_injection(self):
        for value in ({'model': '--dangerously-bypass-approvals-and-sandbox'},
                      {'disabled_mcp': ['x.enabled=true']}, {'disabled_mcp': ['x".enabled']}):
            reply = self.call(value)
            self.assertEqual(reply.returncode, 2)
            self.assertEqual(reply.stdout, '')

    @unittest.skipUnless(shutil.which('codex'), 'requires native Codex CLI')
    def test_pinned_native_cli_applies_mcp_disable_without_changing_config(self):
        native = shutil.which('codex')
        environment = dict(os.environ, CODEX_HOME=str(self.root))
        version = subprocess.run([native, '--version'], cwd=self.root, env=environment,
                                 text=True, capture_output=True, timeout=5)
        if version.stdout.strip() != 'codex-cli 0.180.0':
            self.skipTest('native config contract is pinned to codex-cli 0.180.0')
        config = self.root / 'config.toml'
        original = '[features]\nmulti_agent=true\nmulti_agent_v2=true\n[mcp_servers.fixture]\ncommand="/nonexistent-athena-fixture"\n'
        config.write_text(original)
        result = subprocess.run([native, 'mcp', 'list', '--json', '-c', 'mcp_servers.fixture.enabled=false'],
                                cwd=self.root, env=environment, text=True, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        servers = json.loads(result.stdout)
        self.assertFalse(next(row for row in servers if row['name'] == 'fixture')['enabled'])
        features = subprocess.run([native, *self.restrictions, 'features', 'list'], cwd=self.root, env=environment,
                                  text=True, capture_output=True, timeout=5)
        self.assertEqual(features.returncode, 0, features.stderr)
        for name in ('multi_agent', 'multi_agent_v2'):
            self.assertEqual(next(line for line in features.stdout.splitlines() if line.split() and line.split()[0] == name).split()[-1], 'false')
        self.assertEqual(config.read_text(), original)


if __name__ == '__main__':
    unittest.main(verbosity=2)
