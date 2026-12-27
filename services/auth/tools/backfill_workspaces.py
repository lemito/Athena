"""Provision personal workspaces for existing accounts without changing access.

Run after schema migrations using operator YDB credentials. Each account is
checked in a serializable transaction. The operation is restartable and refuses
inconsistent ownership or revoked/missing membership in existing workspaces.

YDB_ENDPOINT=grpc://localhost:2136 YDB_DATABASE=/local \
    python3 services/auth/tools/backfill_workspaces.py
"""
import datetime
import os

import ydb


def provision(session, user_id):
    workspace_id = 'personal-' + user_id
    params = {'$id': workspace_id, '$owner': user_id}
    with session.transaction(ydb.SerializableReadWrite()) as tx:
        users = tx.execute(session.prepare(
            'DECLARE $owner AS Utf8; SELECT id FROM `auth_users` WHERE id = $owner',
        ), {'$owner': user_id})[0].rows
        if not users:
            raise ValueError('Account no longer exists')
        rows = tx.execute(session.prepare(
            'DECLARE $id AS Utf8; SELECT owner_id, kind FROM `workspaces` WHERE id = $id',
        ), {'$id': workspace_id})[0].rows
        if rows:
            row = rows[0]
            if row['owner_id'] != user_id or row['kind'] != 'personal':
                raise ValueError('Workspace ownership mismatch')
            members = tx.execute(session.prepare(
                'DECLARE $id AS Utf8; DECLARE $owner AS Utf8; '
                'SELECT role, active FROM `workspace_members` '
                'WHERE workspace_id = $id AND user_id = $owner',
            ), params)[0].rows
            if not members or members[0]['role'] != 'Owner' or not members[0]['active']:
                raise ValueError('Workspace owner membership missing or revoked')
            tx.commit()
            return False
        tx.execute(session.prepare(
            'DECLARE $id AS Utf8; DECLARE $owner AS Utf8; DECLARE $now AS Timestamp; '
            'INSERT INTO `workspaces` (id, owner_id, kind, created_at) '
            'VALUES ($id, $owner, "personal"u, $now); '
            'INSERT INTO `workspace_members` (workspace_id, user_id, role, active) '
            'VALUES ($id, $owner, "Owner"u, true)',
        ), dict(params, **{'$now': datetime.datetime.now(datetime.timezone.utc)}),
            commit_tx=True)
        return True


def backfill(pool):
    after = ''
    created = checked = 0
    while True:
        def page(session):
            return session.transaction(ydb.SerializableReadWrite()).execute(
                session.prepare(
                    'DECLARE $after AS Utf8; SELECT id FROM `auth_users` '
                    'WHERE id > $after ORDER BY id LIMIT 100',
                ), {'$after': after}, commit_tx=True,
            )[0].rows
        rows = pool.retry_operation_sync(page)
        if not rows:
            return {'checked': checked, 'created': created}
        for row in rows:
            user_id = row['id']
            created += int(pool.retry_operation_sync(
                lambda session: provision(session, user_id),
            ))
            checked += 1
        after = rows[-1]['id']


def main():
    with ydb.Driver(
        endpoint=os.environ['YDB_ENDPOINT'],
        database='/' + os.getenv('YDB_DATABASE', 'local').strip('/'),
        credentials=ydb.credentials_from_env_variables(),
    ) as driver:
        driver.wait(timeout=60)
        with ydb.SessionPool(driver) as pool:
            result = backfill(pool)
            print(f"Checked {result['checked']} accounts, created {result['created']} workspaces")


if __name__ == '__main__':
    main()
