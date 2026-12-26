"""Apply Athena's YDB schema migrations for deployment and integration tests."""

import os
import re
import sys
import time
from pathlib import Path

import ydb

_TABLE = re.compile(r'^CREATE TABLE `([^\x60]+)`', re.I)
_ADDITION = re.compile(r'^ALTER TABLE `([^\x60]+)` ADD (COLUMN|INDEX) (\w+)', re.I)


def apply_migrations(session, database, migrations):
    """Apply additive DDL. Each statement can safely be picked up after a restart."""
    database = '/' + database.strip('/')
    files = sorted(Path(migrations).glob('*.sql'))
    if not files:
        raise ValueError(f'No migrations in {migrations}')
    for path in files:
        up = path.read_text().split('-- +goose Down', 1)[0].removeprefix('-- +goose Up')
        for part in up.split(';'):
            sql = part.strip()
            if not sql:
                continue
            table = _TABLE.match(sql)
            if table:
                sql = sql.replace('CREATE TABLE', 'CREATE TABLE IF NOT EXISTS', 1)
            else:
                change = _ADDITION.match(sql)
                if not change:
                    raise ValueError(f'Unsupported DDL in {path.name}: {sql}')
                name, kind, field = change.groups()
                schema = session.describe_table(f'{database}/{name}')
                fields = schema.columns if kind.upper() == 'COLUMN' else schema.indexes
                if any(item.name == field for item in fields):
                    continue
            session.execute_scheme(sql)


def main():
    database = '/' + os.getenv('YDB_DATABASE', '/local').strip('/')
    endpoint = os.environ['YDB_ENDPOINT']
    with ydb.Driver(endpoint=endpoint, database=database) as driver:
        driver.wait(timeout=60, fail_fast=True)
        for attempt in range(30):
            try:
                session = driver.table_client.session().create()
                session.execute_scheme('CREATE TABLE IF NOT EXISTS _athena_migration_probe (id Int32, PRIMARY KEY (id))')
                session.execute_scheme('DROP TABLE _athena_migration_probe')
                break
            except ydb.Error:
                if attempt == 29:
                    raise
                time.sleep(2)
        try:
            for directory in sys.argv[1:]:
                apply_migrations(session, database, directory)
        finally:
            session.delete()


if __name__ == '__main__':
    main()
