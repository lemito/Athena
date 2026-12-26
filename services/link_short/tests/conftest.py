import base64
import json
import logging
import os
import runpy
import subprocess
import tempfile
import time
from pathlib import Path

import pytest
import ydb as ydb_native

from pytest_userver.plugins.ydb import client as ydb_client_helper

logger = logging.getLogger(__name__)
pytest_plugins = ['pytest_userver.plugins.core', 'pytest_userver.plugins.ydb']


@pytest.fixture(scope='session')
def rsa_keys():
    private_key = subprocess.run(
        ['openssl', 'genrsa', '-traditional', '2048'],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    public_key = subprocess.run(
        ['openssl', 'rsa', '-pubout'],
        check=True,
        input=private_key,
        capture_output=True,
        text=True,
    ).stdout
    return private_key, public_key


@pytest.fixture(scope='session')
def service_env(ydb_service_settings, rsa_keys):
    environment = {
        'YDB_ENDPOINT': f"{ydb_service_settings.host}:{ydb_service_settings.grpc_port}",
        'YDB_DATABASE': '/' + ydb_service_settings.database.lstrip('/'),
        'ATHENA_AUTH_PUBLIC_KEY': rsa_keys[1],
    }
    secdist = {}
    if os.getenv('ATHENA_TEST_CLICKHOUSE') == '1':
        environment['ATHENA_ANALYTICS_ENABLED'] = 'true'
        secdist['clickhouse_settings'] = {
            f'clickhouse-{role}': {
                'hosts': ['127.0.0.1'],
                'port': int(os.getenv('ATHENA_TEST_CLICKHOUSE_PORT', '19000')),
                'user': f'athena_{role}', 'password': '', 'dbname': 'athena',
            }
            for role in ('reader', 'writer')
        }
    if os.getenv('ATHENA_TEST_KAFKA') == '1':
        environment['ATHENA_KAFKA_ENABLED'] = 'true'
        secdist['kafka_settings'] = {
            name: {'brokers': os.getenv('ATHENA_TEST_KAFKA_BROKER', '127.0.0.1:19092'),
                   'username': '', 'password': ''}
            for name in ('kafka-producer', 'kafka-consumer', 'kafka-consumer-analytics')
        }
        if os.getenv('ATHENA_TEST_CLICKHOUSE') == '1':
            environment['ATHENA_ANALYTICS_CONSUMER_ENABLED'] = 'true'
    if secdist:
        environment['SECDIST_CONFIG'] = json.dumps(secdist)
    return environment


def _encode(value):
    return base64.urlsafe_b64encode(
        json.dumps(value, separators=(',', ':')).encode(),
    ).rstrip(b'=').decode()


def _sign(private_key, signing_input):
    with tempfile.NamedTemporaryFile(mode='w+', delete=True) as key_file:
        key_file.write(private_key)
        key_file.flush()
        return subprocess.run(
            ['openssl', 'dgst', '-sha256', '-sign', key_file.name],
            input=signing_input.encode(),
            check=True,
            capture_output=True,
        ).stdout


@pytest.fixture
def make_auth_header(rsa_keys):
    private_key, _ = rsa_keys

    def make(subject='test-user', *, exp=4_000_000_000):
        header = {'alg': 'RS256', 'typ': 'JWT'}
        payload = {
            'iss': 'athena-auth',
            'aud': ['athena-gateway'],
            'sub': subject,
            'sid': 'session-42',
            'jti': 'token-42',
            'iat': 1_700_000_000,
            'exp': exp,
        }
        signing_input = f'{_encode(header)}.{_encode(payload)}'
        signature = base64.urlsafe_b64encode(
            _sign(private_key, signing_input),
        ).rstrip(b'=').decode()
        return {'Authorization': f'Bearer {signing_input}.{signature}'}

    return make


@pytest.fixture
def auth_header(make_auth_header):
    return make_auth_header()


@pytest.fixture(scope='session')
def _ydb_wait_ready(_ydb_client, ydb_service_settings):
    session = _ydb_client.session

    for attempt in range(30):
        try:
            session.create_table(
                '/{}/_test_ready'.format(ydb_service_settings.database),
                ydb_native.TableDescription()
                .with_primary_key('key')
                .with_columns(
                    ydb_native.Column('key', ydb_native.OptionalType(ydb_native.PrimitiveType.Int32)),
                ),
            )
            session.drop_table('/{}/_test_ready'.format(ydb_service_settings.database))
            logger.info('YDB ready after %.1fs', attempt * 2)
            return
        except Exception:
            if attempt < 29:
                time.sleep(2)

    raise RuntimeError('YDB did not become ready')


@pytest.fixture(scope='session')
def _ydb_prepare(_ydb_wait_ready, _ydb_client, _ydb_state):
    tables = ['analytics_event_quarantine', 'link_codes', 'link_event_quarantine', 'processed_link_events', 'link_outbox', 'links']
    for table in tables:
        ydb_client_helper.drop_table(_ydb_client, table)

    root = Path(__file__).resolve().parents[3]
    migration_module = runpy.run_path(str(root / 'deploy/ydb/migrate.py'))
    migration_module['apply_migrations'](
        _ydb_client.session, _ydb_client.database,
        Path(__file__).parents[1] / 'ydb' / 'migrations',
    )
    _ydb_state.init = True
    _ydb_state.tables.extend(tables)


@pytest.fixture(scope='session', autouse=True)
def _prepare_link_database(_ydb_prepare):
    return None
