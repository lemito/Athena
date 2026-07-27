async def test_create_link_ok(service_client):
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers={'x-user-id': 'test-user'},
    )
    assert response.status == 201
    data = response.json()
    assert 'short_code' in data
    assert 'short_link' in data
    assert data['short_code']
    assert data['short_link']


async def test_create_link_no_user_id(service_client):
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
    )
    assert response.status == 400


async def test_create_link_empty_original_link(service_client):
    response = await service_client.post(
        '/links',
        json={'original_link': ''},
        headers={'x-user-id': 'test-user'},
    )
    assert response.status == 400


async def test_create_link_empty_body(service_client):
    response = await service_client.post(
        '/links',
        json={},
        headers={'x-user-id': 'test-user'},
    )
    assert response.status == 400


async def test_redirect_ok(service_client):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/follow-me'},
        headers={'x-user-id': 'test-user'},
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    response = await service_client.get(
        f'/{short_code}',
        headers={'x-user-id': 'test-user'},
        allow_redirects=False,
    )
    assert response.status == 302


async def test_redirect_not_found(service_client):
    response = await service_client.get(
        '/nonexistent',
        headers={'x-user-id': 'test-user'},
        allow_redirects=False,
    )
    assert response.status == 404


async def test_delete_link_ok(service_client):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/to-delete'},
        headers={'x-user-id': 'test-user'},
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    response = await service_client.delete(
        f'/links/{short_code}',
        headers={'x-user-id': 'test-user'},
    )
    assert response.status == 204


async def test_delete_link_no_user_id(service_client):
    response = await service_client.delete('/links/somecode')
    assert response.status == 400


async def test_delete_link_not_found(service_client):
    response = await service_client.delete(
        '/links/nonexistent',
        headers={'x-user-id': 'test-user'},
    )
    assert response.status == 404


async def test_full_lifecycle(service_client):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/lifecycle'},
        headers={'x-user-id': 'user-full'},
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    follow_resp = await service_client.get(
        f'/{short_code}',
        headers={'x-user-id': 'user-full'},
        allow_redirects=False,
    )
    assert follow_resp.status == 302

    del_resp = await service_client.delete(
        f'/links/{short_code}',
        headers={'x-user-id': 'user-full'},
    )
    assert del_resp.status == 204

    follow_again = await service_client.get(
        f'/{short_code}',
        headers={'x-user-id': 'user-full'},
        allow_redirects=False,
    )
    assert follow_again.status == 404
