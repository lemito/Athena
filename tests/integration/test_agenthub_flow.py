"""AgentHub dev acceptance against explicitly selected isolated YDB.

ATHENA_AGENTHUB_E2E=1 YDB_ENDPOINT=localhost:2136 YDB_DATABASE=local
Optionally set ATHENA_AGENTHUB_TEST_CONTAINER to test database restarts.
"""
import concurrent.futures
import json
import os
from pathlib import Path
import runpy
import subprocess
import time
import uuid

import pytest

pytestmark = pytest.mark.skipif(
    os.getenv('ATHENA_AGENTHUB_E2E') != '1', reason='requires isolated dev YDB',
)


def test_agenthub_flow(tmp_path):
    import requests
    import jsonschema
    import re
    import yaml
    import ydb

    root = Path(__file__).resolve().parents[2]
    base = 'http://127.0.0.1:18182'
    direct = 'http://127.0.0.1:18193'
    contract = yaml.safe_load((root / 'schemas/agenthub/openapi.yaml').read_text())
    private = subprocess.run(['openssl', 'genrsa', '-traditional', '2048'],
                             check=True, capture_output=True, text=True).stdout
    public = subprocess.run(['openssl', 'rsa', '-pubout'], input=private,
                            check=True, capture_output=True, text=True).stdout
    env = dict(os.environ, ATHENA_AUTH_PRIVATE_KEY=private, ATHENA_AUTH_PUBLIC_KEY=public,
               YDB_DATABASE='/' + os.getenv('YDB_DATABASE', 'local').strip('/'),
               AUTH_URL='http://127.0.0.1:18190', AGENTHUB_URL=direct,
               LINK_SHORT_URL='http://127.0.0.1:18180', ATHENA_PUBLIC_ORIGIN=base,
               ATHENA_PUBLIC_URL=base, ATHENA_REGISTRATION_MODE='invite',
               ATHENA_KAFKA_ENABLED='false', ATHENA_ANALYTICS_ENABLED='false',
               ATHENA_ANALYTICS_CONSUMER_ENABLED='false')
    migrate = runpy.run_path(str(root / 'deploy/ydb/migrate.py'))['apply_migrations']
    invites = runpy.run_path(str(root / 'services/auth/tools/invite_codes.py'))
    backfill = runpy.run_path(str(root / 'services/auth/tools/backfill_workspaces.py'))

    def with_database(callback):
        with ydb.Driver(endpoint=env['YDB_ENDPOINT'], database=env['YDB_DATABASE']) as driver:
            driver.wait(timeout=45)
            with ydb.SessionPool(driver) as pool:
                return callback(pool)

    def migrate_all(pool):
        for _ in range(2):
            for service in ('auth', 'link_short', 'agenthub'):
                pool.retry_operation_sync(lambda session: migrate(
                    session, env['YDB_DATABASE'], root / 'services' / service / 'ydb/migrations',
                ))
    with_database(migrate_all)
    processes = {}
    envoy_name = None

    def start(service):
        port = {'auth': 18190, 'link_short': 18180, 'gateway': 18182, 'agenthub': 18193}[service]
        config = yaml.safe_load((root / f'cmake-build-release/services/{service}/config.yaml').read_text())
        config['components_manager']['components']['server']['listener']['address'] = '127.0.0.1'
        variables = yaml.safe_load((root / f'services/{service}/configs/config_vars.yaml').read_text())
        variables['server-port'] = port
        if service == 'gateway':
            variables['grpc-server-port'] = 18181
            variables['web-dir'] = str(root / 'services/gateway/web')
        config_path = tmp_path / f'{service}-config.yaml'
        variables_path = tmp_path / f'{service}-vars.yaml'
        config_path.write_text(yaml.safe_dump(config))
        variables_path.write_text(yaml.safe_dump(variables))
        with (tmp_path / f'{service}.log').open('a') as log:
            processes[service] = subprocess.Popen([
                str(root / f'cmake-build-release/services/{service}/{service}'),
                '--config', str(config_path), '--config_vars', str(variables_path),
            ], cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            assert processes[service].poll() is None, f'{service} exited, see test log'
            try:
                if requests.get(f'http://127.0.0.1:{port}/ready', timeout=2).status_code == 200:
                    return
            except requests.RequestException:
                pass
            time.sleep(.2)
        raise AssertionError(f'{service} readiness timeout')

    def stop(service):
        process = processes.pop(service, None)
        if process:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)

    def call(method, path, status, headers=None, endpoint=None, **kwargs):
        response = requests.request(method, (endpoint or base) + path, headers=headers,
                                    timeout=10, allow_redirects=False, **kwargs)
        assert response.status_code == status, (method, path, response.status_code, response.text[:300])
        if path.startswith('/api/v1/') and status in (200, 201):
            route = path.split('?')[0]
            for template, operations in contract['paths'].items():
                pattern = re.sub(r'\{[^}]+\}', '[^/]+', template)
                if re.fullmatch(pattern, route):
                    schema = operations[method.lower()]['responses'][str(status)]['content']['application/json']['schema']
                    jsonschema.validate(response.json(), dict(schema, components=contract['components']))
                    break
        return response

    try:
        for service in ('auth', 'link_short', 'gateway', 'agenthub'):
            start(service)
        if os.getenv('ATHENA_AGENTHUB_TEST_ENVOY') == '1':
            envoy_name = 'athena-agenthub-test-envoy'
            config = yaml.safe_load((root / 'deploy/envoy/envoy.yaml').read_text())
            listener = config['static_resources']['listeners'][0]['address']['socket_address']
            listener.update(address='127.0.0.1', port_value=18183)
            cluster = config['static_resources']['clusters'][0]
            cluster['type'] = 'STATIC'
            address = cluster['load_assignment']['endpoints'][0]['lb_endpoints'][0]['endpoint']['address']['socket_address']
            address.update(address='127.0.0.1', port_value=18182)
            config_path = tmp_path / 'envoy.yaml'
            config_path.write_text(yaml.safe_dump(config))
            image = yaml.safe_load((root / 'compose.yaml').read_text())['services']['envoy']['image']
            subprocess.run(['docker', 'run', '--detach', '--name', envoy_name, '--network', 'host',
                            '--memory', '128m', '--cpus', '1', '--volume', f'{config_path}:/etc/envoy/envoy.yaml:ro',
                            image, '--config-path', '/etc/envoy/envoy.yaml', '--concurrency', '1'],
                           check=True, capture_output=True)
            base = 'http://127.0.0.1:18183'
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                try:
                    if requests.get(base + '/ping', timeout=2).status_code == 200:
                        break
                except requests.RequestException:
                    pass
                time.sleep(.2)
        codes = with_database(lambda pool: pool.retry_operation_sync(
            lambda session: invites['issue_codes'](session, count=2),
        ))
        accounts = []
        for code in codes:
            account = call('POST', '/auth/register', 201, json={
                'email': uuid.uuid4().hex + '@example.com', 'password': 'agenthub test password',
                'invite_code': code,
            }).json()
            accounts.append(account)
        alice, bob = accounts
        owner = {'Authorization': 'Bearer ' + alice['access_token']}
        other = {'Authorization': 'Bearer ' + bob['access_token']}
        workspace = call('GET', '/auth/workspace', 200, owner).json()
        assert workspace['owner_id'] == alice['user']['id']
        call('GET', '/auth/me', 200, owner)
        assert call('GET', '/auth/workspace', 200, dict(other, **{'x-user-id': alice['user']['id']})).json()['id'] != workspace['id']
        # Reproduce a pre-H1 account on this dev database, then apply backfill twice.
        def legacy(session):
            session.transaction(ydb.SerializableReadWrite()).execute(session.prepare(
                'DECLARE $id AS Utf8; DELETE FROM `workspace_members` WHERE workspace_id=$id; '
                'DELETE FROM `workspaces` WHERE id=$id',
            ), {'$id': workspace['id']}, commit_tx=True)
        with_database(lambda pool: pool.retry_operation_sync(legacy))
        first = with_database(backfill['backfill'])
        second = with_database(backfill['backfill'])
        assert first['created'] == 1 and second['created'] == 0
        assert call('GET', '/auth/workspace', 200, owner).json() == workspace
        with_database(migrate_all)
        link = call('POST', '/links', 201, owner, json={'original_link': 'https://example.com/agenthub'}).json()
        call('GET', '/' + link['short_code'], 302)
        call('DELETE', '/links/' + link['short_code'], 404, other)
        for endpoint in (base, direct):
            call('GET', '/api/v1/devices', 401, endpoint=endpoint)
            call('GET', '/api/v1/devices', 401, {'Authorization': 'Bearer invalid'}, endpoint=endpoint)
        device_id = uuid.uuid4().hex
        device_body = {'id': device_id, 'name': 'Linux dev', 'platform': 'linux-x86_64', 'agent_version': 'test'}
        device = call('POST', '/api/v1/devices', 201, owner, json=device_body).json()
        token = device['device_token']
        repeated = call('POST', '/api/v1/devices', 200, owner, json=device_body).json()
        assert 'device_token' not in repeated and repeated['id'] == device_id
        call('POST', '/api/v1/devices', 409, owner, json=dict(device_body, name='different'))
        assert call('GET', '/api/v1/devices', 200, other).json()['items'] == []
        session_id = uuid.uuid4().hex
        session_body = {'id': session_id, 'device_id': device_id, 'title': 'First session', 'provider': 'codex'}
        writer = dict(owner, **{'X-Device-Token': token})
        call('POST', '/api/v1/sessions', 403, owner, json=session_body)
        call('POST', '/api/v1/sessions', 201, writer, json=session_body)
        call('POST', '/api/v1/sessions', 200, writer, json=session_body)
        event = {'id': uuid.uuid4().hex, 'sequence': 1, 'kind': 'message', 'payload': {'text': 'test event'}}
        events_path = f'/api/v1/sessions/{session_id}/events'
        call('POST', events_path, 409, writer, json=dict(event, sequence=2))
        call('POST', events_path, 201, writer, json=event)
        call('POST', events_path, 200, writer, json=event)
        call('POST', events_path, 409, writer, json=dict(event, payload={'text': 'changed'}))
        call('POST', events_path, 409, writer, json=dict(event, sequence=2))
        call('POST', events_path, 413, writer, json=dict(event, payload={'text': 'x' * 17000}))
        call('GET', events_path, 404, other)
        call('POST', events_path, 404, dict(other, **{'X-Device-Token': token}), json=event)
        call('GET', events_path + '?after=-1', 400, owner)
        call('GET', '/api/v1/sessions?after=invalid', 400, owner)
        assert call('GET', '/api/v1/sessions', 200, owner).json()['items'][0]['last_sequence'] == 1
        # Concurrent delivery of the next event commits exactly once.
        next_event = dict(event, id=uuid.uuid4().hex, sequence=2)
        def append(_):
            return requests.post(base + events_path, headers=writer, json=next_event, timeout=10).status_code
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            assert sorted(pool.map(append, range(2))) == [200, 201]
        history = call('GET', events_path, 200, owner).json()
        assert [row['sequence'] for row in history['items']] == [1, 2]
        assert call('GET', events_path + '?after=1', 200, owner).json()['items'] == history['items'][1:]
        stop('agenthub')
        call('GET', '/links', 200, owner)
        call('GET', '/api/v1/devices', 503, owner)
        start('agenthub')
        assert call('GET', events_path, 200, owner).json() == history
        container = os.getenv('ATHENA_AGENTHUB_TEST_CONTAINER')
        if container:
            subprocess.run(['docker', 'restart', container], check=True, capture_output=True)
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                try:
                    if requests.get(direct + '/ready', timeout=2).status_code == 200:
                        break
                except requests.RequestException:
                    pass
                time.sleep(.3)
            assert call('GET', events_path, 200, owner).json() == history
            assert call('GET', '/auth/workspace', 200, owner).json() == workspace
        # Membership is resolved through auth on every operation, including direct requests.
        def revoke_membership(session):
            session.transaction(ydb.SerializableReadWrite()).execute(session.prepare(
                'DECLARE $id AS Utf8; UPDATE `workspace_members` SET active=false WHERE workspace_id=$id',
            ), {'$id': workspace['id']}, commit_tx=True)
        with_database(lambda pool: pool.retry_operation_sync(revoke_membership))
        call('GET', '/api/v1/devices', 403, owner, endpoint=direct)
        call('POST', events_path, 403, writer, json=dict(event, id=uuid.uuid4().hex, sequence=3))
        def restore_membership(session):
            session.transaction(ydb.SerializableReadWrite()).execute(session.prepare(
                'DECLARE $id AS Utf8; UPDATE `workspace_members` SET active=true WHERE workspace_id=$id',
            ), {'$id': workspace['id']}, commit_tx=True)
        with_database(lambda pool: pool.retry_operation_sync(restore_membership))
        call('DELETE', '/api/v1/devices/' + device_id, 404, other)
        call('DELETE', '/api/v1/devices/' + device_id, 204, owner)
        call('DELETE', '/api/v1/devices/' + device_id, 204, owner)
        call('POST', events_path, 403, writer, json=dict(event, id=uuid.uuid4().hex, sequence=3))
        call('POST', '/api/v1/devices', 409, owner, json=device_body)
        assert call('GET', events_path, 200, owner).json() == history
        refreshed = call('POST', '/auth/refresh', 200, json={'refresh_token': alice['refresh_token']}).json()
        call('GET', '/auth/workspace', 200, {'Authorization': 'Bearer ' + refreshed['access_token']})
        call('POST', '/auth/logout', 204, json={'refresh_token': refreshed['refresh_token']})
        call('POST', '/auth/refresh', 401, json={'refresh_token': refreshed['refresh_token']})
        # Exercise the real CLI against the same authenticated backend with a protocol fixture.
        import sys
        daemon = root / 'cmake-build-release/services/agentd/athena-agentd'
        client_state = tmp_path / 'agentd-state'
        fixture = tmp_path / 'codex-fixture'
        fixture.write_text('#!' + sys.executable + '\n' +
            'import json,sys\n'
            'if "--version" in sys.argv:\n print("codex-cli 0.180.0"); raise SystemExit(0)\n'
            'sys.stdin.read()\n'
            'for event in [{"type":"thread.started","thread_id":"fixture"},'
            '{"type":"item.completed","item":{"type":"agent_message","text":"CLI captured reply"}},'
            '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1}}]: print(json.dumps(event),flush=True)\n')
        fixture.chmod(0o700)
        prompt = tmp_path / 'prompt.txt'
        prompt.write_text('Capture a test session')

        def agent(command, *arguments, expected=0, stdin=None):
            result = subprocess.run([str(daemon), command, '--state', str(client_state), *arguments],
                                    input=stdin, text=True, capture_output=True, timeout=20)
            assert result.returncode == expected, (command, result.stderr)
            return result.stdout

        agent('login', '--server', base, '--email', bob['user']['email'], stdin='agenthub test password\n')
        agent('register', '--name', 'Native CLI', '--codex', str(fixture))
        agent('run', '--offline', '--project', str(tmp_path), '--prompt-file', str(prompt),
              '--title', 'CLI integration', '--codex', str(fixture))
        state = json.loads(agent('status'))
        cli_session = state['sessions'][0]['id']
        assert state['pending_events'] > 0
        stop('agenthub')
        agent('sync', expected=1)
        assert json.loads(agent('status'))['pending_events'] == state['pending_events']
        start('agenthub')
        agent('sync')
        assert json.loads(agent('status'))['pending_events'] == 0
        cli_path = f'/api/v1/sessions/{cli_session}/events'
        cli_history = call('GET', cli_path, 200, other).json()
        assert any('CLI captured reply' in json.dumps(row['payload']) for row in cli_history['items'])
        assert cli_history['items'][-1]['payload']['state'] == 'completed'
        agent('sync')
        assert call('GET', cli_path, 200, other).json() == cli_history
        call('GET', cli_path, 404, owner)
        # Raw device credentials and event payloads must not be present in service logs.
        for log in tmp_path.glob('*.log'):
            text = log.read_text()
            assert token not in text and 'test event' not in text
    finally:
        if envoy_name:
            subprocess.run(['docker', 'rm', '--force', '--volumes', envoy_name], check=False, capture_output=True)
        for service in list(processes):
            stop(service)
