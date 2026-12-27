import asyncio
import datetime
import runpy
import uuid
from pathlib import Path

import pytest

_INVITES = runpy.run_path(
    str(Path(__file__).resolve().parents[1] / 'tools' / 'invite_codes.py'),
)
_PASSWORD = 'correct horse battery staple'


def _issue(ydb_client, **kwargs):
    return _INVITES['issue_codes'](ydb_client.session, **kwargs)[0]


async def _register(service_client, ydb_client, email=None, invite_code=None):
    email = email or f'{uuid.uuid4().hex}@example.com'
    if invite_code is None:
        invite_code = _issue(ydb_client)
    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': _PASSWORD, 'invite_code': invite_code},
    )
    assert response.status == 201
    return email, response.json()


async def test_ping(service_client):
    response = await service_client.get('/ping')
    assert response.status == 200


@pytest.mark.parametrize('registration_mode', ['closed', 'invalid-mode'], indirect=True)
@pytest.mark.uservice_oneshot
async def test_direct_registration_fails_closed(service_client, _ydb_client, registration_mode):
    code = _issue(_ydb_client)
    response = await service_client.post('/auth/register', json={
        'email': f'{uuid.uuid4().hex}@example.com',
        'password': _PASSWORD,
        'invite_code': code,
    })
    assert response.status == 403
    row = _ydb_client.execute(
        'SELECT used_at FROM `auth_invites` WHERE code_hash = '
        f'"{_INVITES["hash_code"](code)}"u',
    )[0].rows[0]
    assert row['used_at'] is None


async def test_register_login_and_current_user(service_client, _ydb_client):
    email, tokens = await _register(service_client, _ydb_client)

    assert tokens['token_type'] == 'Bearer'
    assert tokens['access_token']
    assert tokens['refresh_token']
    assert tokens['user']['email'] == email
    assert tokens['expires_in'] == 900

    response = await service_client.get(
        '/auth/me',
        headers={'Authorization': f"Bearer {tokens['access_token']}"},
    )
    assert response.status == 200
    assert response.json()['email'] == email

    response = await service_client.post(
        '/auth/login',
        json={'email': email, 'password': _PASSWORD},
    )
    assert response.status == 200
    assert response.json()['user']['id'] == tokens['user']['id']


async def test_register_requires_invite_code(service_client, _ydb_client):
    email = f'{uuid.uuid4().hex}@example.com'
    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': _PASSWORD},
    )
    assert response.status == 400

    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': _PASSWORD, 'invite_code': ''},
    )
    assert response.status == 400

    response = await service_client.post(
        '/auth/login',
        json={'email': email, 'password': _PASSWORD},
    )
    assert response.status == 401


async def test_unknown_invite_code_is_rejected(service_client):
    response = await service_client.post(
        '/auth/register',
        json={
            'email': f'{uuid.uuid4().hex}@example.com',
            'password': _PASSWORD,
            'invite_code': '0' * 40,
        },
    )
    assert response.status == 400
    assert response.json()['code'] == 'invalid_invite'


async def test_invite_code_is_single_use(service_client, _ydb_client):
    code = _issue(_ydb_client)
    await _register(service_client, _ydb_client, invite_code=code)

    response = await service_client.post(
        '/auth/register',
        json={
            'email': f'{uuid.uuid4().hex}@example.com',
            'password': _PASSWORD,
            'invite_code': code,
        },
    )
    assert response.status == 400
    assert response.json()['code'] == 'invalid_invite'


async def test_invite_code_accepts_pasted_whitespace_and_case(service_client, _ydb_client):
    code = _issue(_ydb_client)
    pasted = f' {code.upper()[:20]}\n{code.upper()[20:]} '
    await _register(service_client, _ydb_client, invite_code=pasted)


async def test_expired_invite_code_is_rejected(service_client, _ydb_client):
    expired = _INVITES['issue_codes'](
        _ydb_client.session,
        ttl_hours=1,
        now=datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(hours=2),
    )[0]
    response = await service_client.post(
        '/auth/register',
        json={
            'email': f'{uuid.uuid4().hex}@example.com',
            'password': _PASSWORD,
            'invite_code': expired,
        },
    )
    assert response.status == 400
    assert response.json()['code'] == 'invalid_invite'


async def test_revoked_invite_code_is_rejected(service_client, _ydb_client):
    code = _issue(_ydb_client)
    _INVITES['revoke_code'](_ydb_client.session, code)
    response = await service_client.post(
        '/auth/register',
        json={
            'email': f'{uuid.uuid4().hex}@example.com',
            'password': _PASSWORD,
            'invite_code': code,
        },
    )
    assert response.status == 400
    assert response.json()['code'] == 'invalid_invite'


async def test_duplicate_registration_is_conflict(service_client, _ydb_client):
    email, _ = await _register(service_client, _ydb_client)

    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': _PASSWORD, 'invite_code': _issue(_ydb_client)},
    )
    assert response.status == 409


async def test_email_conflict_does_not_consume_invite_code(service_client, _ydb_client):
    email, _ = await _register(service_client, _ydb_client)
    code = _issue(_ydb_client)

    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': _PASSWORD, 'invite_code': code},
    )
    assert response.status == 409

    await _register(service_client, _ydb_client, invite_code=code)


async def test_parallel_registration_with_one_invite_creates_one_account(
    service_client, _ydb_client,
):
    code = _issue(_ydb_client)
    emails = [f'{uuid.uuid4().hex}@example.com' for _ in range(2)]
    responses = await asyncio.gather(
        *(
            service_client.post(
                '/auth/register',
                json={'email': email, 'password': _PASSWORD, 'invite_code': code},
            )
            for email in emails
        ),
    )
    assert sorted(response.status for response in responses) == [201, 400]


async def test_parallel_registration_creates_one_account(service_client, _ydb_client):
    email = f'{uuid.uuid4().hex}@example.com'
    responses = await asyncio.gather(
        *(
            service_client.post(
                '/auth/register',
                json={
                    'email': email,
                    'password': _PASSWORD,
                    'invite_code': _issue(_ydb_client),
                },
            )
            for _ in range(2)
        ),
    )
    assert sorted(response.status for response in responses) == [201, 409]


async def test_wrong_password_is_unauthorized(service_client, _ydb_client):
    email, _ = await _register(service_client, _ydb_client)

    response = await service_client.post(
        '/auth/login',
        json={'email': email, 'password': 'wrong password'},
    )
    assert response.status == 401


async def test_refresh_rotates_and_rejects_replay(service_client, _ydb_client):
    _, tokens = await _register(service_client, _ydb_client)

    response = await service_client.post(
        '/auth/refresh',
        json={'refresh_token': tokens['refresh_token']},
    )
    assert response.status == 200
    rotated = response.json()
    assert rotated['refresh_token'] != tokens['refresh_token']

    response = await service_client.post(
        '/auth/refresh',
        json={'refresh_token': tokens['refresh_token']},
    )
    assert response.status == 401

    response = await service_client.post(
        '/auth/refresh',
        json={'refresh_token': rotated['refresh_token']},
    )
    assert response.status == 401


async def test_logout_revokes_refresh_token(service_client, _ydb_client):
    _, tokens = await _register(service_client, _ydb_client)

    response = await service_client.post(
        '/auth/logout',
        json={'refresh_token': tokens['refresh_token']},
        headers={'Authorization': f"Bearer {tokens['access_token']}"},
    )
    assert response.status == 204

    response = await service_client.post(
        '/auth/refresh',
        json={'refresh_token': tokens['refresh_token']},
    )
    assert response.status == 401


async def test_protected_endpoint_rejects_missing_or_malformed_authorization(service_client):
    response = await service_client.get('/auth/me')
    assert response.status == 401

    response = await service_client.get(
        '/auth/me',
        headers={'Authorization': 'Basic not-a-bearer-token'},
    )
    assert response.status == 401


async def test_parallel_refresh_revokes_the_winning_token(service_client, _ydb_client):
    _, tokens = await _register(service_client, _ydb_client)
    session = {'refresh_token': tokens['refresh_token']}
    responses = await asyncio.gather(
        service_client.post('/auth/refresh', json=session),
        service_client.post('/auth/refresh', json=session),
    )
    assert sorted(response.status for response in responses) == [200, 401]
    winner = next(response.json() for response in responses if response.status == 200)
    response = await service_client.post(
        '/auth/refresh',
        json={'refresh_token': winner['refresh_token']},
    )
    assert response.status == 401


async def test_legacy_refresh_session_gets_a_family(service_client, _ydb_client):
    import hashlib

    _, tokens = await _register(service_client, _ydb_client)
    old_token = tokens['refresh_token']
    token_hash = hashlib.sha256(old_token.encode()).hexdigest()
    _ydb_client.execute(
        'UPDATE auth_refresh_sessions SET family_id = NULL WHERE token_hash = "'
        + token_hash + '"u',
    )
    first = await service_client.post('/auth/refresh', json={'refresh_token': old_token})
    assert first.status == 200
    replay = await service_client.post('/auth/refresh', json={'refresh_token': old_token})
    assert replay.status == 401
    fresh = await service_client.post(
        '/auth/refresh', json={'refresh_token': first.json()['refresh_token']},
    )
    assert fresh.status == 401


async def test_personal_workspace_registration_and_isolation(service_client, _ydb_client):
    _, alice = await _register(service_client, _ydb_client)
    _, bob = await _register(service_client, _ydb_client)
    workspaces = []
    for account in (alice, bob):
        headers = {'Authorization': f"Bearer {account['access_token']}",
                   'x-user-id': bob['user']['id']}
        response = await service_client.get('/auth/workspace', headers=headers)
        assert response.status == 200
        workspace = response.json()
        assert workspace['owner_id'] == account['user']['id']
        assert workspace['role'] == 'Owner'
        assert workspace['kind'] == 'personal'
        repeated = await service_client.get('/auth/workspace', headers=headers)
        assert repeated.json() == workspace
        workspaces.append(workspace['id'])
    assert workspaces[0] != workspaces[1]
    response = await service_client.get('/auth/workspace')
    assert response.status == 401
    response = await service_client.get('/auth/workspace', headers={'Authorization': 'Bearer invalid'})
    assert response.status == 401


async def test_workspace_backfill_and_revoked_membership(service_client, _ydb_client):
    _, account = await _register(service_client, _ydb_client)
    user_id = account['user']['id']
    workspace_id = 'personal-' + user_id
    headers = {'Authorization': f"Bearer {account['access_token']}"}
    # Reproduce an account created before workspace provisioning existed.
    _ydb_client.execute(
        f'DELETE FROM `workspace_members` WHERE workspace_id = "{workspace_id}"u; '
        f'DELETE FROM `workspaces` WHERE id = "{workspace_id}"u;',
    )
    response = await service_client.get('/auth/workspace', headers=headers)
    assert response.status == 200
    assert response.json()['id'] == workspace_id
    _ydb_client.execute(
        f'UPDATE `workspace_members` SET active = false WHERE workspace_id = "{workspace_id}"u;',
    )
    response = await service_client.get('/auth/workspace', headers=headers)
    assert response.status == 403
    row = _ydb_client.execute(
        f'SELECT active FROM `workspace_members` WHERE workspace_id = "{workspace_id}"u',
    )[0].rows[0]
    assert row['active'] is False


async def test_registration_provisions_workspace_atomically(service_client, _ydb_client):
    _, account = await _register(service_client, _ydb_client)
    user_id = account['user']['id']
    rows = _ydb_client.execute(
        f'SELECT owner_id FROM `workspaces` WHERE id = "personal-{user_id}"u',
    )[0].rows
    assert len(rows) == 1
    assert rows[0]['owner_id'] == user_id


async def test_workspace_ownership_mismatch_is_not_repaired(service_client, _ydb_client):
    _, alice = await _register(service_client, _ydb_client)
    _, bob = await _register(service_client, _ydb_client)
    workspace_id = 'personal-' + alice['user']['id']
    _ydb_client.execute(
        f'UPDATE `workspaces` SET owner_id = "{bob["user"]["id"]}"u '
        f'WHERE id = "{workspace_id}"u',
    )
    response = await service_client.get('/auth/workspace', headers={
        'Authorization': f"Bearer {alice['access_token']}",
    })
    assert response.status == 403


async def test_concurrent_legacy_workspace_provisioning(service_client, _ydb_client):
    _, account = await _register(service_client, _ydb_client)
    workspace_id = 'personal-' + account['user']['id']
    _ydb_client.execute(
        f'DELETE FROM `workspace_members` WHERE workspace_id = "{workspace_id}"u; '
        f'DELETE FROM `workspaces` WHERE id = "{workspace_id}"u;',
    )
    responses = await asyncio.gather(*[
        service_client.get('/auth/workspace', headers={
            'Authorization': f"Bearer {account['access_token']}",
        }) for _ in range(2)
    ])
    assert all(response.status == 200 for response in responses)
    assert responses[0].json() == responses[1].json()


async def test_operator_workspace_backfill(service_client, _ydb_client):
    _, account = await _register(service_client, _ydb_client)
    workspace_id = 'personal-' + account['user']['id']
    _ydb_client.execute(
        f'DELETE FROM `workspace_members` WHERE workspace_id = "{workspace_id}"u; '
        f'DELETE FROM `workspaces` WHERE id = "{workspace_id}"u;',
    )
    module = runpy.run_path(str(Path(__file__).parents[1] / 'tools/backfill_workspaces.py'))
    assert module['provision'](_ydb_client.session, account['user']['id']) is True
    assert module['provision'](_ydb_client.session, account['user']['id']) is False

    class Pool:
        def retry_operation_sync(self, callback):
            return callback(_ydb_client.session)

    assert module['backfill'](Pool()) == {'checked': 1, 'created': 0}
    _ydb_client.execute(
        f'UPDATE `workspace_members` SET active = false WHERE workspace_id = "{workspace_id}"u;',
    )
    with pytest.raises(ValueError, match='revoked'):
        module['provision'](_ydb_client.session, account['user']['id'])
