import logging
import time

import pytest
import yaml as _yaml

from pytest_userver.plugins.ydb import client as ydb_client_helper

import ydb as ydb_native

logger = logging.getLogger(__name__)


pytest_plugins = [
    'pytest_userver.plugins.core', 'pytest_userver.plugins.ydb'
]


if hasattr(_yaml, 'CLoader'):
    _YamlLoader = _yaml.CLoader
else:
    _YamlLoader = _yaml.Loader


@pytest.fixture(scope='session')
def service_env(ydb_service_settings):
    return {
        'YDB_ENDPOINT': f"grpc://{ydb_service_settings.host}:{ydb_service_settings.grpc_port}",
        'YDB_DATABASE': ydb_service_settings.database,
    }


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
def _ydb_prepare(
    _ydb_wait_ready,
    _ydb_client,
    _ydb_service_schemas,
    ydb_service_settings,
    _ydb_state,
    ydb_migration_dir,
    goose_binary_path,
):
    if _ydb_service_schemas and ydb_migration_dir.exists():
        raise Exception(
            'Both ydb/schema and ydb/migrations exist, which are mutually exclusive',
        )

    for schema_path in _ydb_service_schemas:
        with open(schema_path) as fp:
            tables_schemas = _yaml.load(fp.read(), Loader=_YamlLoader)
        for table_schema in tables_schemas:
            ydb_client_helper.drop_table(_ydb_client, table_schema['path'])
            ydb_client_helper.create_table(_ydb_client, table_schema)
            _ydb_state.tables.append(table_schema['path'])

    _ydb_state.init = True
