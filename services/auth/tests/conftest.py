import subprocess
import time
from pathlib import Path

import pytest
import ydb

from pytest_userver.plugins.ydb import client as ydb_client_helper

pytest_plugins = [
    'pytest_userver.plugins.core',
    'pytest_userver.plugins.ydb',
]

USERVER_CONFIG_HOOKS = ['userver_config_auth']


@pytest.fixture(scope='session')
def service_secdist_path():
    return Path(__file__).parents[1] / 'configs' / 'secure_data.json'


@pytest.fixture(scope='session')
def userver_config_auth():
    def do_patch(config_yaml, config_vars):
        result = subprocess.run(
            ['openssl', 'genrsa', '-traditional', '2048'],
            check=True,
            capture_output=True,
            text=True,
        )
        config_vars['auth-private-key'] = result.stdout
        public_key = subprocess.run(
            ['openssl', 'rsa', '-pubout'],
            check=True,
            input=result.stdout,
            capture_output=True,
            text=True,
        )
        config_vars['auth-public-key'] = public_key.stdout

    return do_patch


@pytest.fixture(scope='session')
def service_env(ydb_service_settings):
    return {
        'YDB_ENDPOINT': f'grpc://{ydb_service_settings.host}:{ydb_service_settings.grpc_port}',
        'YDB_DATABASE': ydb_service_settings.database,
    }


@pytest.fixture(scope='session')
def _ydb_wait_ready(_ydb_client, ydb_service_settings):
    for attempt in range(30):
        try:
            _ydb_client.session.create_table(
                f'/{ydb_service_settings.database}/_auth_test_ready',
                ydb.TableDescription()
                .with_primary_key('key')
                .with_columns(
                    ydb.Column('key', ydb.OptionalType(ydb.PrimitiveType.Int32)),
                ),
            )
            _ydb_client.session.drop_table(
                f'/{ydb_service_settings.database}/_auth_test_ready',
            )
            return
        except Exception:
            if attempt == 29:
                raise
            time.sleep(2)


@pytest.fixture(scope='session')
def _ydb_prepare(_ydb_wait_ready, _ydb_client, _ydb_state):
    for table in ('auth_outbox', 'auth_refresh_sessions', 'auth_users'):
        ydb_client_helper.drop_table(_ydb_client, table)

    ydb_client_helper.create_table(
        _ydb_client,
        {
            'path': 'auth_users',
            'primary_key': ['id'],
            'schema': [
                {'name': 'id', 'type': 'Utf8'},
                {'name': 'email', 'type': 'Utf8'},
                {'name': 'password_salt', 'type': 'Utf8'},
                {'name': 'password_hash', 'type': 'Utf8'},
                {'name': 'created_at', 'type': 'Timestamp'},
            ],
            'indexes': [
                {'name': 'email_index', 'index_columns': ['email']},
            ],
        },
    )
    ydb_client_helper.create_table(
        _ydb_client,
        {
            'path': 'auth_refresh_sessions',
            'primary_key': ['token_hash'],
            'schema': [
                {'name': 'token_hash', 'type': 'Utf8'},
                {'name': 'user_id', 'type': 'Utf8'},
                {'name': 'session_id', 'type': 'Utf8'},
                {'name': 'family_id', 'type': 'Utf8'},
                {'name': 'created_at', 'type': 'Timestamp'},
                {'name': 'expires_at', 'type': 'Timestamp'},
                {'name': 'revoked', 'type': 'Bool'},
            ],
            'indexes': [
                {'name': 'user_id_index', 'index_columns': ['user_id']},
            ],
        },
    )
    ydb_client_helper.create_table(
        _ydb_client,
        {
            'path': 'auth_outbox',
            'primary_key': ['event_id'],
            'schema': [
                {'name': 'event_id', 'type': 'Utf8'},
                {'name': 'event_type', 'type': 'Utf8'},
                {'name': 'event_version', 'type': 'Uint32'},
                {'name': 'aggregate_id', 'type': 'Utf8'},
                {'name': 'payload', 'type': 'Utf8'},
                {'name': 'occurred_at', 'type': 'Timestamp'},
                {'name': 'published_at', 'type': 'Timestamp', 'nullable': True},
            ],
            'indexes': [
                {'name': 'pending_index', 'index_columns': ['published_at']},
            ],
        },
    )
    _ydb_state.init = True
    _ydb_state.tables.extend(['auth_users', 'auth_refresh_sessions', 'auth_outbox'])


@pytest.fixture(scope='session', autouse=True)
def _prepare_auth_database(_ydb_prepare):
    return None
