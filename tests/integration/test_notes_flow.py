"""Run with ATHENA_NOTES_E2E=1 against an isolated, initialized YTsaurus."""
import os

import pytest


@pytest.mark.skipif(os.getenv('ATHENA_NOTES_E2E') != '1', reason='requires isolated YTsaurus')
def test_native_notes_flow(tmp_path):
    import base64
    import json
    from pathlib import Path
    import subprocess
    import time
    import uuid

    import requests
    import yaml

    root = Path(__file__).resolve().parents[2]
    private = subprocess.run(['openssl', 'genrsa', '-traditional', '2048'], check=True, capture_output=True).stdout
    public = subprocess.run(['openssl', 'rsa', '-pubout'], input=private, check=True, capture_output=True).stdout.decode()
    key_path = tmp_path / 'key.pem'
    key_path.write_bytes(private)
    key_path.chmod(0o600)
    owner = str(uuid.uuid4())

    def token(subject):
        def enc(value):
            return base64.urlsafe_b64encode(json.dumps(value).encode()).rstrip(b'=').decode()
        message = enc({'alg': 'RS256', 'typ': 'JWT'}) + '.' + enc({
            'iss': 'athena-auth', 'aud': ['athena-gateway'], 'sub': subject,
            'sid': 'notes-test', 'jti': str(uuid.uuid4()), 'iat': int(time.time()), 'exp': int(time.time()) + 600,
        })
        signature = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(key_path)],
                                   input=message.encode(), capture_output=True, check=True).stdout
        return 'Bearer ' + message + '.' + base64.urlsafe_b64encode(signature).rstrip(b'=').decode()

    own, foreign = token(owner), token(str(uuid.uuid4()))
    env = dict(os.environ, ATHENA_AUTH_PUBLIC_KEY=public, BOOKKEEPER_URL='http://127.0.0.1:18092')
    processes = []
    logs = []

    def start(service, port):
        config = yaml.safe_load((root / f'cmake-build-release/services/{service}/config.yaml').read_text())
        config['components_manager']['components']['server']['listener']['address'] = '127.0.0.1'
        variables = yaml.safe_load((root / f'services/{service}/configs/config_vars.yaml').read_text())
        variables['server-port'] = port
        if service == 'gateway':
            variables['grpc-server-port'] = 18091
            variables['web-dir'] = str(root / 'services/gateway/web')
        config_path, vars_path = tmp_path / (service + '.yaml'), tmp_path / (service + '-vars.yaml')
        config_path.write_text(yaml.safe_dump(config)); vars_path.write_text(yaml.safe_dump(variables))
        log = (tmp_path / (service + '.log')).open('w'); logs.append(log)
        process = subprocess.Popen([str(root / f'cmake-build-release/services/{service}/{service}'),
                                    '--config', str(config_path), '--config_vars', str(vars_path)],
                                   env=env, cwd=root, stdout=log, stderr=subprocess.STDOUT)
        processes.append(process)
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            assert process.poll() is None, f'{service} startup failed; inspect {log.name}'
            try:
                if requests.get(f'http://127.0.0.1:{port}/ping', timeout=1).status_code == 200:
                    return
            except requests.RequestException:
                pass
            time.sleep(.2)
        raise AssertionError('service startup timeout')

    def call(method, path, expected, bearer=own, direct=False, **kwargs):
        headers = {'Authorization': bearer} if bearer else {}
        headers['x-user-id'] = owner  # Never grants foreign/no-bearer access.
        result = requests.request(method, f'http://127.0.0.1:{18092 if direct else 18082}' + path,
                                  headers=headers, timeout=12, **kwargs)
        assert result.status_code == expected, (method, path, result.status_code, expected)
        return result

    try:
        start('bookkeeper', 18092)
        start('gateway', 18082)
        draft = {'title': 'Первая заметка', 'body': 'Привет Мир <script>alert(1)</script>', 'tags': ['работа']}
        call('POST', '/notes', 401, bearer=None, json=draft)
        call('POST', '/notes', 401, bearer=None, direct=True, json=draft)
        note = call('POST', '/notes', 201, json=draft).json()
        path = '/notes/' + note['id']
        assert note['version'] == 1 and note['body'] == draft['body']
        assert call('GET', path, 200).json() == note
        for direct in (False, True):
            call('GET', path, 404, bearer=foreign, direct=direct)
            call('PATCH', path, 404, bearer=foreign, direct=direct, json=dict(draft, version=1))
            call('DELETE', path + '?version=1', 404, bearer=foreign, direct=direct)
        assert call('GET', '/notes', 200, bearer=foreign).json()['notes'] == []
        assert call('POST', '/notes/search', 200, bearer=foreign, json={'query': 'Привет'}).json()['notes'] == []
        found = call('POST', '/notes/search', 200, json={'query': 'пРИВЕТ мИР'}).json()
        assert found['notes'][0]['id'] == note['id']
        assert call('GET', '/notes?tag=missing', 200).json()['notes'] == []
        edited = dict(draft, title='Правка', body='Изменённый текст', tags=['личное'])
        updated = call('PATCH', path, 200, json=dict(edited, version=1)).json()
        assert updated['version'] == 2
        assert updated['id'] == note['id'] and updated['created_at'] == note['created_at']
        assert updated['updated_at'] >= note['updated_at']
        for field in ('title', 'body', 'tags'):
            assert updated[field] == edited[field]
        assert call('GET', path, 200).json() == updated
        call('PATCH', path, 409, json=dict(draft, version=1))
        call('DELETE', path + '?version=1', 409)
        call('POST', '/notes', 400, json=dict(draft, body='я' * 32769))
        call('POST', '/notes', 400, json=dict(draft, title='я' * 201))
        call('POST', '/notes', 400, json=dict(draft, tags=['x', 'x']))
        call('POST', '/notes', 400, json={'title': ' ', 'body': '\t', 'tags': []})
        call('GET', '/notes?limit=51', 400)
        call('GET', '/notes?cursor=bad', 400)
        second = call('POST', '/notes', 201, json=draft).json()
        page = call('GET', '/notes?limit=1', 200).json()
        assert len(page['notes']) == 1 and page['cursor']
        cursor = page['cursor']
        call('GET', '/notes?cursor=' + cursor, 400, bearer=foreign)
        next_page = call('GET', '/notes?limit=1&cursor=' + cursor, 200).json()
        assert next_page['notes'][0]['id'] != page['notes'][0]['id']
        # A bounded filtered scan must return continuation even without matches.
        import runpy
        storage = runpy.run_path(str(root / 'deploy/ytsaurus/manage.py'))['Client'](
            os.environ['ATHENA_YT_PROXY'], os.environ['ATHENA_YT_TOKEN'])
        table = os.getenv('ATHENA_YT_TABLE', '//home/athena/dev/bookkeeper/notes')
        bulk = [dict(owner_id=owner, note_id=uuid.uuid4().hex, title='Page', body='\x01' * 65536,
                     tags='[]', created_at=1, updated_at=1, version=1) for _ in range(101)]
        for offset in range(0, len(bulk), 16):
            storage.call('insert_rows', {'path': table}, rows=bulk[offset:offset + 16])
        seen = set()
        cursor = None
        while True:
            page = call('GET', '/notes', 200, params={
                'limit': 1, **({'cursor': cursor} if cursor else {})}).json()
            for listed in page['notes']:
                assert listed['id'] not in seen
                seen.add(listed['id'])
            cursor = page['cursor']
            if not cursor:
                break
        assert seen == {note['id'], second['id']} | {row['note_id'] for row in bulk}
        missing = call('POST', '/notes/search', 200, json={'query': 'absent-needle', 'limit': 1}).json()
        assert missing['notes'] == [] and missing['cursor']
        tail = call('POST', '/notes/search', 200, json={
            'query': 'absent-needle', 'limit': 1, 'cursor': missing['cursor']}).json()
        assert tail['notes'] == [] and tail['cursor'] is None
        empty = call('GET', '/notes?tag=missing', 200).json()
        assert empty['notes'] == [] and empty['cursor']
        final = call('GET', '/notes?tag=missing&cursor=' + empty['cursor'], 200).json()
        assert final['notes'] == [] and final['cursor'] is None
        storage.call('delete_rows', {'path': table}, rows=[
            {'owner_id': owner, 'note_id': row['note_id']} for row in bulk])
        # A service restart preserves all content/versions in the real backend.
        processes[0].terminate(); processes[0].wait(timeout=15)
        start('bookkeeper', 18092)
        assert call('GET', path, 200).json() == updated
        assert call('GET', '/ready', 200, direct=True).status_code == 200
        container = os.getenv('ATHENA_TEST_YT_CONTAINER')
        if container:
            try:
                subprocess.run(['docker', 'stop', '--timeout', '20', container], check=True, capture_output=True)
                call('POST', '/notes', 503, json=draft)
                call('GET', '/ready', 503, direct=True)
                call('GET', '/ping', 200)
            finally:
                subprocess.run(['docker', 'start', container], check=True, capture_output=True)
            deadline = time.monotonic() + 90
            while requests.get('http://127.0.0.1:18092/ready', timeout=5).status_code != 200:
                assert time.monotonic() < deadline, 'YT did not recover after restart'
                time.sleep(.5)
            assert call('GET', path, 200).json() == updated
        call('DELETE', path + '?version=2', 204)
        call('GET', path, 404)
        call('DELETE', '/notes/' + second['id'] + '?version=1', 204)
    finally:
        for process in reversed(processes):
            if process.poll() is None:
                process.terminate()
                try: process.wait(timeout=15)
                except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
        for log in logs:
            log.close()
