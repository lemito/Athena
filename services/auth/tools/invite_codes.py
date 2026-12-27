"""Issue and revoke single-use Athena invitation codes.

The operator runs this script against Athena's YDB and shares each printed
code privately. Only a SHA-256 hash of a code is stored, so the plaintext code
is available exactly once, at issuance.

Usage:
    YDB_ENDPOINT=grpc://localhost:2136 YDB_DATABASE=/local \
        python3 services/auth/tools/invite_codes.py issue --ttl-hours 24
    ... invite_codes.py revoke <code>
    ... invite_codes.py list
"""

import argparse
import datetime
import hashlib
import os
import secrets
import sys

import ydb

CODE_BYTES = 20
DEFAULT_TTL_HOURS = 24

_INSERT_INVITE = (
    'DECLARE $code_hash AS Utf8; DECLARE $created_at AS Timestamp; '
    'DECLARE $expires_at AS Timestamp; '
    'INSERT INTO `auth_invites` '
    '(code_hash, created_at, expires_at, used_at, used_by, revoked) '
    'VALUES ($code_hash, $created_at, $expires_at, NULL, NULL, false)'
)

_REVOKE_INVITE = (
    'DECLARE $code_hash AS Utf8; '
    'UPDATE `auth_invites` SET revoked = true WHERE code_hash = $code_hash'
)

_LIST_INVITES = (
    'SELECT code_hash, created_at, expires_at, used_at, revoked '
    'FROM `auth_invites` ORDER BY created_at DESC LIMIT 100'
)


def normalize_code(code):
    """Strip whitespace and fold hex case so the operator can paste loosely."""
    return ''.join(code.split()).lower()


def hash_code(code):
    return hashlib.sha256(normalize_code(code).encode('utf-8')).hexdigest()


def _utc_now():
    return datetime.datetime.now(datetime.timezone.utc)


def _prepare(session, query):
    return session.prepare(query)


def issue_codes(session, ttl_hours=DEFAULT_TTL_HOURS, count=1, now=None):
    """Create ``count`` invitation codes and return their plaintext values."""
    if ttl_hours <= 0:
        raise ValueError('ttl_hours must be positive')
    if count <= 0:
        raise ValueError('count must be positive')
    created_at = now or _utc_now()
    expires_at = created_at + datetime.timedelta(hours=ttl_hours)
    prepared = _prepare(session, _INSERT_INVITE)
    codes = []
    for _ in range(count):
        code = secrets.token_hex(CODE_BYTES)
        with session.transaction(ydb.SerializableReadWrite()) as tx:
            tx.execute(
                prepared,
                {
                    '$code_hash': hash_code(code),
                    '$created_at': created_at,
                    '$expires_at': expires_at,
                },
                commit_tx=True,
            )
        codes.append(code)
    return codes


def revoke_code(session, code):
    """Revoke an invitation. Revoking an unknown code is a no-op."""
    prepared = _prepare(session, _REVOKE_INVITE)
    with session.transaction(ydb.SerializableReadWrite()) as tx:
        tx.execute(
            prepared,
            {'$code_hash': hash_code(code)},
            commit_tx=True,
        )


def list_invites(session):
    with session.transaction(ydb.StaleReadOnly()) as tx:
        result_sets = tx.execute(_LIST_INVITES)
        return result_sets[0].rows if result_sets else []


def _expired(value):
    if isinstance(value, (int, float)):
        value = datetime.datetime.fromtimestamp(value / 1_000_000, datetime.timezone.utc)
    if value.tzinfo is None:
        value = value.replace(tzinfo=datetime.timezone.utc)
    return value <= _utc_now()


def _print_list(rows):
    for row in rows:
        code_hash = bytes(row['code_hash']).decode() if isinstance(row['code_hash'], bytes) else row['code_hash']
        status = 'revoked' if row['revoked'] else ('used' if row['used_at'] is not None else ('expired' if _expired(row['expires_at']) else 'active'))
        print(f'{code_hash[:16]}... {status}')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest='command', required=True)

    issue_parser = subparsers.add_parser('issue', help='issue new invitation codes')
    issue_parser.add_argument('--ttl-hours', type=int, default=DEFAULT_TTL_HOURS)
    issue_parser.add_argument('--count', type=int, default=1)

    revoke_parser = subparsers.add_parser('revoke', help='revoke an invitation code')
    revoke_parser.add_argument('code')

    subparsers.add_parser('list', help='list invitation metadata')

    args = parser.parse_args(argv)

    endpoint = os.environ['YDB_ENDPOINT']
    database = '/' + os.environ.get('YDB_DATABASE', '/local').strip('/')
    with ydb.Driver(endpoint=endpoint, database=database) as driver:
        driver.wait(timeout=60)
        session = driver.table_client.session().create()
        try:
            if args.command == 'issue':
                for code in issue_codes(session, args.ttl_hours, args.count):
                    print(code)
            elif args.command == 'revoke':
                revoke_code(session, args.code)
                print('revoked')
            else:
                _print_list(list_invites(session))
        finally:
            session.delete()
    return 0


if __name__ == '__main__':
    sys.exit(main())
