"""Operator tools for the pinned local YTsaurus cluster (Python stdlib only)."""
import argparse
import hashlib
import json
import os
import re
import time
import urllib.error
import urllib.request
from pathlib import Path

SCHEMA = [dict(name=name, type=kind, required=True, **({'sort_order': 'ascending'} if key else {}))
          for name, kind, key in [('owner_id', 'string', True), ('note_id', 'string', True),
              ('title', 'utf8', False), ('body', 'utf8', False), ('tags', 'string', False),
              ('created_at', 'int64', False), ('updated_at', 'int64', False), ('version', 'int64', False)]]
FORMAT = {'$value': 'json', '$attributes': {'encode_utf8': False}}


class Client:
    def __init__(self, proxy, token):
        self.proxy, self.token = proxy.rstrip('/'), token

    def call(self, command, params=None, rows=None, write=False):
        params = dict(params or {})
        params['output_format'] = FORMAT
        headers = {'Authorization': 'OAuth ' + self.token, 'X-YT-Header-Format': 'json'}
        if rows is not None:
            params['input_format'] = FORMAT
            body = ''.join(json.dumps(row, ensure_ascii=False) + '\n' for row in rows).encode()
            method = 'PUT'
            headers['X-YT-Parameters'] = json.dumps(params)
        elif write:
            body, method = json.dumps(params).encode(), 'POST'
            headers['Content-Type'] = 'application/json'
        else:
            body, method = None, 'GET'
            headers['X-YT-Parameters'] = json.dumps(params)
        request = urllib.request.Request(self.proxy + '/api/v4/' + command, data=body,
                                         headers=headers, method=method)
        try:
            with urllib.request.urlopen(request, timeout=15) as response:
                raw = response.read(16 * 1024 * 1024 + 1)
                if len(raw) > 16 * 1024 * 1024:
                    raise RuntimeError('YTsaurus response exceeds limit')
                error = json.loads(response.headers.get('X-YT-Error', '{}'))
                if error.get('code'):
                    raise RuntimeError(json.dumps(error))
        except urllib.error.HTTPError as error:
            # Operator diagnostics only. The application must never return these to users.
            raise RuntimeError(error.read(8192).decode()) from None
        if not raw:
            return None
        if command in ('select_rows', 'lookup_rows'):
            return [json.loads(line) for line in raw.splitlines() if line.strip()]
        result = json.loads(raw)
        return result.get('value', result)

    def get(self, path):
        return self.call('get', {'path': path})

    def create(self, kind, path, attributes=None):
        return self.call('create', {'type': kind, 'path': path, 'attributes': attributes or {},
                                   'recursive': True, 'ignore_existing': True}, write=True)


def schema_matches(actual):
    if isinstance(actual, dict):
        if actual.get('$attributes') != {'strict': True, 'unique_keys': True}:
            return False
        actual = actual['$value']
    return [{key: column[key] for key in ('name', 'type', 'required', 'sort_order') if key in column}
            for column in actual] == SCHEMA


def initialize(client, root, app_token):
    if not re.fullmatch(r'//home/athena/[a-zA-Z0-9_-]+/bookkeeper', root):
        raise ValueError('root must be //home/athena/<environment>/bookkeeper')
    if len(app_token) < 24:
        raise ValueError('ATHENA_YT_TOKEN must contain at least 24 characters')
    name = 'athena-bookkeeper-' + root.split('/')[4]
    client.call('create', {'type': 'user', 'attributes': {'name': name}, 'ignore_existing': True}, write=True)
    token_path = '//sys/cypress_tokens/' + hashlib.sha256(app_token.encode()).hexdigest()
    client.create('map_node', token_path, {'user': name})
    if client.get(token_path + '/@user') != name:
        raise ValueError('application token belongs to another user')
    client.create('map_node', root, {'inherit_acl': False, 'acl': [
        {'action': 'allow', 'subjects': [name], 'permissions': ['read', 'write']}]})
    # Check existing ACL rather than silently broadening or replacing permissions.
    acl = client.get(root + '/@acl')
    if acl != [{'action': 'allow', 'subjects': [name], 'permissions': ['read', 'write'],
                'inheritance_mode': 'object_and_descendants'}]:
        raise ValueError('unexpected application root ACL')
    table = root + '/notes'
    client.create('table', table, {'dynamic': True, 'schema': SCHEMA})
    if not schema_matches(client.get(table + '/@schema')) or not client.get(table + '/@dynamic'):
        raise ValueError('incompatible existing notes table; data was preserved')
    if client.get(table + '/@tablet_state') != 'mounted':
        client.call('mount_table', {'path': table}, write=True)
    deadline = time.monotonic() + 60
    while client.get(table + '/@tablet_state') != 'mounted':
        if time.monotonic() > deadline:
            raise TimeoutError('notes table did not mount')
        time.sleep(.2)
    # After a restart metadata may say mounted before tablet recovery finishes.
    while True:
        try:
            client.call('select_rows', {'query': '* from [' + table + '] limit 1'})
            break
        except RuntimeError:
            if time.monotonic() > deadline:
                raise
            time.sleep(.5)
    return table


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument('action', choices=['init', 'export', 'restore'])
    parser.add_argument('--root', default='//home/athena/dev/bookkeeper')
    parser.add_argument('--file', type=Path)
    args = parser.parse_args()
    client = Client(os.getenv('ATHENA_YT_PROXY', 'http://127.0.0.1:18000'), os.environ['ATHENA_YT_ADMIN_TOKEN'])
    if args.action == 'init':
        initialize(client, args.root, os.environ['ATHENA_YT_TOKEN'])
        print('notes table mounted; schema and ACL checked')
    elif args.action == 'export':
        if not args.file:
            parser.error('--file is required')
        # Intended for a maintenance window with bookkeeper stopped.
        rows = client.call('select_rows', {'query': '* from [' + args.root + '/notes] limit 100001'})
        if len(rows) > 100000:
            raise ValueError('export limit exceeded; use native table backup')
        descriptor = os.open(args.file, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(descriptor, 'w') as output:
            json.dump({'schema': SCHEMA, 'rows': rows}, output, ensure_ascii=False)
        print('exported', len(rows), 'rows')
    else:
        if not args.file:
            parser.error('--file is required')
        backup = json.loads(args.file.read_text())
        if backup['schema'] != SCHEMA:
            raise ValueError('incompatible backup schema')
        if client.call('exists', {'path': args.root + '/notes'}):
            raise ValueError('restore requires a fresh destination; existing data preserved')
        table = initialize(client, args.root, os.environ['ATHENA_YT_TOKEN'])
        client.call('insert_rows', {'path': table}, rows=backup['rows'])
        restored = client.call('select_rows', {'query': '* from [' + table + '] limit 100001'})
        key = lambda row: (row['owner_id'], row['note_id'])
        if sorted(restored, key=key) != sorted(backup['rows'], key=key):
            raise RuntimeError('restored rows differ from backup')
        print('restored and compared', len(restored), 'rows')


if __name__ == '__main__':
    main()
