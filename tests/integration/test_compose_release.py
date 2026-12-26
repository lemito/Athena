"""Run against an isolated Compose deployment with compose.test.yaml.

Set ATHENA_COMPOSE_E2E=1, ATHENA_COMPOSE_PROJECT, and ATHENA_BASE_URL.
The tests deliberately stop and restart isolated test services.
"""

import base64
import json
import os
import runpy
import subprocess
import time
import uuid
from pathlib import Path

import jsonschema
import pytest
import requests

pytestmark = pytest.mark.skipif(
    os.getenv('ATHENA_COMPOSE_E2E') != '1',
    reason='requires a dedicated Athena Compose project',
)
ROOT = Path(__file__).resolve().parents[2]
BASE = os.getenv('ATHENA_BASE_URL', 'http://localhost:8082').rstrip('/')
AUTH_TOPIC = 'athena.auth.user-registered.v1'
CLICK_TOPIC = 'athena.link.clicked.v1'


def compose(*args, input=None, timeout=90):
    return subprocess.run(
        [
            'docker', 'compose', '-p', os.environ['ATHENA_COMPOSE_PROJECT'],
            '-f', 'compose.yaml', '-f', 'compose.test.yaml', *args,
        ],
        cwd=ROOT, check=True, input=input, text=True, capture_output=True, timeout=timeout,
    ).stdout


def call(method, path, status, **kwargs):
    response = requests.request(method, BASE + path, timeout=5, allow_redirects=False, **kwargs)
    assert response.status_code == status, (path, response.status_code)
    return response


def issue_invite():
    import ydb

    invites = runpy.run_path(str(ROOT / 'services/auth/tools/invite_codes.py'))
    endpoint = f"localhost:{os.getenv('ATHENA_TEST_YDB_PORT', '2136')}"
    with ydb.Driver(endpoint=endpoint, database='/local') as driver:
        driver.wait(timeout=10)
        session = driver.table_client.session().create()
        try:
            return invites['issue_codes'](session)[0]
        finally:
            session.delete()


def account():
    credentials = {
        'email': f'e2e-{uuid.uuid4().hex}@example.com',
        'password': 'local test account password',
    }
    response = call('POST', '/auth/register', 201, json={
        **credentials, 'invite_code': issue_invite(),
    })
    return credentials, response.json()


def authorization(session):
    return {'Authorization': f"Bearer {session['access_token']}"}


def schema(name):
    return json.loads((ROOT / 'schemas' / 'events' / name).read_text())


def messages(topic):
    raw = compose(
        'exec', '-T', 'kafka', '/opt/kafka/bin/kafka-console-consumer.sh',
        '--bootstrap-server', 'kafka:9094', '--topic', topic, '--from-beginning',
        '--timeout-ms', '4000', '--property', 'print.key=true', '--property', 'key.separator=\t',
    )
    return [(line.split('\t', 1)[0], json.loads(line.split('\t', 1)[1]))
            for line in raw.splitlines() if '\t' in line]


def eventually(fn, seconds=45):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        result = fn()
        if result:
            return result
        time.sleep(0.5)
    pytest.fail('Athena did not reach the expected state before the deadline')


def wait_ready():
    def ready():
        try:
            return requests.get(BASE + '/ready', timeout=2).status_code == 200
        except requests.RequestException:
            return False
    eventually(ready)


def clicks(headers, code):
    page = call('GET', '/links?limit=100', 200, headers=headers).json()
    return next(row['clicks'] for row in page['links'] if row['short_code'] == code)


def test_http_lifecycle_and_durability():
    wait_ready()
    credentials, owner = account()
    _, stranger = account()
    logged_in = call('POST', '/auth/login', 200, json=credentials).json()
    session = call(
        'POST', '/auth/refresh', 200, json={'refresh_token': logged_in['refresh_token']},
    ).json()
    headers = authorization(session)
    destination = 'https://example.com/athena'
    link = call('POST', '/links', 201, json={'original_link': destination}, headers=headers).json()
    code = link['short_code']
    call('GET', '/links', 200, headers=headers)
    call('DELETE', f'/links/{code}', 404, headers=authorization(stranger))
    redirect = call('GET', f'/{code}', 302)
    assert redirect.headers['Location'] == destination

    prefix, payload, signature = session['access_token'].split('.')
    claims = json.loads(base64.urlsafe_b64decode(payload + '=' * (-len(payload) % 4)))
    claims['exp'] = 1
    changed = base64.urlsafe_b64encode(json.dumps(claims).encode()).decode().rstrip('=')
    call('GET', '/links', 401, headers={'Authorization': f'Bearer {prefix}.{changed}.{signature}'})

    compose('restart', 'ydb', 'auth', 'link_short')
    wait_ready()
    assert call('POST', '/auth/login', 200, json=credentials).json()['user']['id'] == owner['user']['id']
    call('GET', f'/{code}', 302)
    call('DELETE', f'/links/{code}', 204, headers=headers)
    call('GET', f'/{code}', 404)


def test_kafka_registration_and_click_recovery():
    wait_ready()
    _, session = account()
    headers = authorization(session)
    user = session['user']['id']
    registration = eventually(lambda: next(
        (event for key, event in messages(AUTH_TOPIC) if key == user), None,
    ))
    jsonschema.validate(registration, schema('event_envelope.yaml'), format_checker=jsonschema.FormatChecker())
    jsonschema.validate(registration['payload'], schema('auth_user_registered.yaml'))
    assert registration['payload'] == {'user_id': user}

    code = call('POST', '/links', 201, headers=headers, json={'original_link': 'https://example.com'}).json()['short_code']
    call('GET', f'/{code}', 302)
    eventually(lambda: clicks(headers, code) == 1)
    original = eventually(lambda: next(
        ((key, event) for key, event in messages(CLICK_TOPIC) if key == code), None,
    ))
    key, event = original
    jsonschema.validate(event, schema('event_envelope.yaml'), format_checker=jsonschema.FormatChecker())
    jsonschema.validate(event['payload'], schema('link_clicked.yaml'))

    compose('restart', 'link_short')
    wait_ready()
    compose(
        'exec', '-T', 'kafka', '/opt/kafka/bin/kafka-console-producer.sh',
        '--bootstrap-server', 'kafka:9094', '--topic', CLICK_TOPIC,
        '--property', 'parse.key=true', '--property', 'key.separator=\t',
        input=f'{key}\t{json.dumps(event)}\n',
    )
    call('GET', f'/{code}', 302)
    eventually(lambda: clicks(headers, code) == 2)

    compose('stop', 'kafka')
    try:
        call('GET', '/ready', 200)
        for _ in range(3):
            call('GET', f'/{code}', 302)
        assert clicks(headers, code) == 2
    finally:
        compose('start', 'kafka')
    eventually(lambda: clicks(headers, code) == 5, seconds=120)


def test_redirect_fails_when_outbox_cannot_be_written():
    import ydb

    wait_ready()
    _, session = account()
    link = call(
        'POST', '/links', 201, headers=authorization(session),
        json={'original_link': 'https://example.com/'},
    ).json()
    endpoint = f"localhost:{os.getenv('ATHENA_TEST_YDB_PORT', '2136')}"
    with ydb.Driver(endpoint=endpoint, database='/local') as driver:
        driver.wait(timeout=10)
        connection = driver.table_client.session().create()
        connection.execute_scheme('ALTER TABLE link_outbox RENAME TO offline_link_outbox')
        try:
            call('GET', f"/{link['short_code']}", 503)
        finally:
            connection.execute_scheme('ALTER TABLE offline_link_outbox RENAME TO link_outbox')
            connection.delete()
