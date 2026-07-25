import pytest

pytest_plugins = [
    'pytest_userver.plugins.core', 'pytest_userver.plugins.ydb'
]

@pytest.fixture(scope='session')
def ydb_service_custom_env():
    return {
        'YDB_USE_IN_MEMORY_PDISKS': 'true',
    }