"""Exercise dev tooling without requiring a YDB server."""
import datetime
from pathlib import Path
import runpy
import sys
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]


def test_invite_status_precedence(monkeypatch, capsys):
    monkeypatch.setitem(sys.modules, 'ydb', SimpleNamespace())
    tool = runpy.run_path(str(ROOT / 'services/auth/tools/invite_codes.py'))
    expired = datetime.datetime(2000, 1, 1, tzinfo=datetime.timezone.utc)
    future = datetime.datetime(2100, 1, 1, tzinfo=datetime.timezone.utc)
    rows = [dict(code_hash='a' * 64, expires_at=ttl, used_at=used, revoked=revoked)
            for ttl, used, revoked in [(expired, None, True), (expired, expired, False),
                                      (expired, None, False), (future, None, False)]]
    tool['_print_list'](rows)
    assert [line.split()[-1] for line in capsys.readouterr().out.splitlines()] == [
        'revoked', 'used', 'expired', 'active']


def test_migration_waits_for_discovery_and_retries_session(monkeypatch):
    calls = []
    class NotReady(Exception):
        pass
    class Session:
        def create(self):
            calls.append('create')
            if calls.count('create') < 3:
                raise NotReady()
            return self
        def execute_scheme(self, sql):
            calls.append(sql)
        def delete(self):
            calls.append('delete')
    class Driver:
        def __init__(self, **kwargs):
            self.table_client = SimpleNamespace(session=Session)
        def __enter__(self):
            return self
        def __exit__(self, *args):
            pass
        def wait(self, **kwargs):
            assert kwargs == {'timeout': 60}
    monkeypatch.setitem(sys.modules, 'ydb', SimpleNamespace(Driver=Driver, Error=NotReady))
    monkeypatch.setenv('YDB_ENDPOINT', 'grpc://cold-start:2136')
    monkeypatch.setattr(sys, 'argv', ['migrate.py'])
    monkeypatch.setattr('time.sleep', lambda delay: calls.append(delay))
    runpy.run_path(str(ROOT / 'deploy/ydb/migrate.py'))['main']()
    assert calls.count('create') == 3
    assert calls.count(2) == 2
    assert calls[-1] == 'delete'
