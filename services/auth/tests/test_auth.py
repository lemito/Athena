import uuid


async def _register(service_client):
    email = f'{uuid.uuid4().hex}@example.com'
    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': 'correct horse battery staple'},
    )
    assert response.status == 201
    return email, response.json()


async def test_ping(service_client):
    response = await service_client.get('/ping')
    assert response.status == 200


async def test_register_login_and_current_user(service_client):
    email, tokens = await _register(service_client)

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
        json={'email': email, 'password': 'correct horse battery staple'},
    )
    assert response.status == 200
    assert response.json()['user']['id'] == tokens['user']['id']


async def test_duplicate_registration_is_conflict(service_client):
    email, _ = await _register(service_client)

    response = await service_client.post(
        '/auth/register',
        json={'email': email, 'password': 'correct horse battery staple'},
    )
    assert response.status == 409


async def test_wrong_password_is_unauthorized(service_client):
    email, _ = await _register(service_client)

    response = await service_client.post(
        '/auth/login',
        json={'email': email, 'password': 'wrong password'},
    )
    assert response.status == 401


async def test_refresh_rotates_and_rejects_replay(service_client):
    _, tokens = await _register(service_client)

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


async def test_logout_revokes_refresh_token(service_client):
    _, tokens = await _register(service_client)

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
    assert response.status == 400

    response = await service_client.get(
        '/auth/me',
        headers={'Authorization': 'Basic not-a-bearer-token'},
    )
    assert response.status == 401
