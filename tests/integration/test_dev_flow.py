"""Opt-in native dev smoke test; uses an explicitly selected, isolated YDB and Kafka."""

import os

import pytest


@pytest.mark.skipif(os.getenv('ATHENA_NATIVE_E2E') != '1', reason='requires isolated dev backends')
def test_native_dev_flow():
    import json
    import os
    from pathlib import Path
    import runpy
    import subprocess
    import tempfile
    import time
    import uuid
    from http.cookies import SimpleCookie

    import requests
    import yaml
    import ydb

    root = Path(__file__).resolve().parents[2]
    base = 'http://127.0.0.1:18082'
    private = subprocess.run(['openssl', 'genrsa', '-traditional', '2048'], check=True, capture_output=True, text=True).stdout
    public = subprocess.run(['openssl', 'rsa', '-pubout'], input=private, check=True, capture_output=True, text=True).stdout
    env = dict(os.environ, YDB_ENDPOINT=os.environ['YDB_ENDPOINT'], YDB_DATABASE='/' + os.getenv('YDB_DATABASE', 'local').strip('/'),
               ATHENA_AUTH_PRIVATE_KEY=private, ATHENA_AUTH_PUBLIC_KEY=public,
               ATHENA_REGISTRATION_MODE='invite', ATHENA_PUBLIC_ORIGIN=base,
               ATHENA_PUBLIC_URL=base, LINK_SHORT_URL='http://127.0.0.1:18080',
               AUTH_URL='http://127.0.0.1:18090', ATHENA_KAFKA_ENABLED='true',
               ATHENA_ANALYTICS_ENABLED='false', ATHENA_ANALYTICS_CONSUMER_ENABLED='false')
    env['SECDIST_CONFIG'] = json.dumps({'kafka_settings': {
        name: {'brokers': os.getenv('ATHENA_TEST_KAFKA_BROKER', '127.0.0.1:19092'), 'username': '', 'password': ''}
        for name in ('kafka-producer', 'kafka-consumer')
    }})

    def call(method, path, expected, **kwargs):
        response = requests.request(method, base + path, timeout=8, allow_redirects=False, **kwargs)
        assert response.status_code == expected, (method, path, response.status_code, expected)
        return response

    def refresh_cookie(response):
        return SimpleCookie(response.headers['Set-Cookie'])['__Secure-athena-refresh'].value

    def bearer(session):
        return {'Authorization': 'Bearer ' + session['access_token']}

    migrations = runpy.run_path(str(root / 'deploy/ydb/migrate.py'))
    with ydb.Driver(endpoint=os.environ['YDB_ENDPOINT'], database=env['YDB_DATABASE']) as driver:
        driver.wait(timeout=10)
        connection = driver.table_client.session().create()
        try:
            for _ in range(2):
                for service in ('auth', 'link_short'):
                    migrations['apply_migrations'](
                        connection, env['YDB_DATABASE'], root / 'services' / service / 'ydb/migrations',
                    )
        finally:
            connection.delete()

    processes = []
    with tempfile.TemporaryDirectory(prefix='athena-dev-flow-') as directory:
        directory = Path(directory)
        try:
            for service, port in (('auth', 18090), ('link_short', 18080), ('gateway', 18082)):
                config = yaml.safe_load((root / 'cmake-build-release/services' / service / 'config.yaml').read_text())
                config['components_manager']['components']['server']['listener']['address'] = '127.0.0.1'
                config_path = directory / f'{service}-config.yaml'
                config_path.write_text(yaml.safe_dump(config))
                variables = yaml.safe_load((root / 'services' / service / 'configs/config_vars.yaml').read_text())
                variables['server-port'] = port
                if service == 'gateway':
                    variables['grpc-server-port'] = 18081
                    variables['web-dir'] = str(root / 'services/gateway/web')
                variables_path = directory / f'{service}-vars.yaml'
                variables_path.write_text(yaml.safe_dump(variables))
                with (directory / f'{service}.log').open('w') as log:
                    process = subprocess.Popen([
                        str(root / 'cmake-build-release/services' / service / service),
                        '--config', str(config_path), '--config_vars', str(variables_path),
                    ], cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT)
                processes.append(process)
            deadline = time.monotonic() + 40
            while True:
                if any(process.poll() is not None for process in processes):
                    for log in directory.glob('*.log'):
                        for line in log.read_text().splitlines():
                            if 'Loading failed:' in line or 'error while loading' in line or 'Error while' in line:
                                print(log.name, json.loads(line).get('text', '')[:1500] if line.startswith('{') else line[:500])
                    raise RuntimeError('a dev service exited during startup')
                try:
                    if requests.get(base + '/ready', timeout=2).status_code == 200:
                        break
                except requests.RequestException:
                    pass
                assert time.monotonic() < deadline, 'dev services did not become ready'
                time.sleep(0.25)
            assert 'Athena Links' in call('GET', '/', 200).text
            call('GET', '/assets/links.js', 200)
            call('GET', '/assets/links.css', 200)
            call('POST', '/tests/log_flush', 404, json={})
            invites = runpy.run_path(str(root / 'services/auth/tools/invite_codes.py'))
            with ydb.Driver(endpoint=os.environ['YDB_ENDPOINT'], database='/' + os.getenv('YDB_DATABASE', 'local').strip('/')) as driver:
                driver.wait(timeout=10)
                connection = driver.table_client.session().create()
                try:
                    codes = invites['issue_codes'](connection, count=2)
                finally:
                    connection.delete()
            accounts = []
            for code in codes:
                credentials = {'email': f'{uuid.uuid4().hex}@example.com', 'password': 'dev smoke password'}
                response = call('POST', '/auth/register', 201, headers={'Origin': base}, json={**credentials, 'invite_code': code})
                assert 'refresh_token' not in response.json()
                cookie = SimpleCookie(response.headers['Set-Cookie'])['__Secure-athena-refresh']
                assert cookie['secure'] and cookie['httponly'] and cookie['samesite'] == 'Strict'
                accounts.append((credentials, response.json(), cookie.value))
            credentials, owner, cookie = accounts[0]
            _, other, _ = accounts[1]
            assert call('GET', '/auth/me', 200, headers=bearer(owner)).json()['id'] == owner['user']['id']
            created = call('POST', '/links', 201, headers=bearer(owner), json={'original_link': 'https://example.com/dev-flow'}).json()
            code = created['short_code']
            assert call('GET', f'/{code}', 302).headers['Location'] == 'https://example.com/dev-flow'
            assert call('GET', '/links', 200, headers=bearer(other)).json()['links'] == []
            call('DELETE', f'/links/{code}', 404, headers=bearer(other))
            call('GET', '/links', 401, headers={'x-user-id': owner['user']['id']})
            call('POST', '/auth/refresh', 403, headers={'Origin': 'https://unrelated.example', 'Cookie': f'__Secure-athena-refresh={cookie}'}, json={})
            refreshed = call('POST', '/auth/refresh', 200, headers={'Origin': base, 'Cookie': f'__Secure-athena-refresh={cookie}'}, json={})
            rotated = refresh_cookie(refreshed)
            call('POST', '/auth/refresh', 401, headers={'Origin': base, 'Cookie': f'__Secure-athena-refresh={cookie}'}, json={})
            call('POST', '/auth/refresh', 401, headers={'Origin': base, 'Cookie': f'__Secure-athena-refresh={rotated}'}, json={})
            logged_in = call('POST', '/auth/login', 200, headers={'Origin': base}, json=credentials)
            current = refresh_cookie(logged_in)
            response = call('POST', '/auth/logout', 204, headers={'Origin': base, 'Cookie': f'__Secure-athena-refresh={current}'}, json={})
            assert SimpleCookie(response.headers['Set-Cookie'])['__Secure-athena-refresh']['max-age'] == '0'
            call('POST', '/auth/refresh', 401, headers={'Origin': base, 'Cookie': f'__Secure-athena-refresh={current}'}, json={})
            call('DELETE', f'/links/{code}', 204, headers=bearer(owner))
            call('GET', f'/{code}', 404)
            print('Native dev flow: two accounts, assets, links, cookie rotation/replay/logout, ownership: PASS')
        finally:
            for process in processes:
                if process.poll() is None:
                    process.terminate()
            for process in processes:
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
