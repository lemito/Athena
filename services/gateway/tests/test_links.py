import pytest


# POST /links


async def test_create_link_ok(service_client, mockserver):
    """Gateway proxies POST /links to link_short and returns 201."""

    @mockserver.handler('/link-short/links')
    def _mock_create(request):
        assert request.method == 'POST'
        assert request.headers.get('x-user-id') == 'user-42'
        body = request.json
        assert 'original_link' in body
        return mockserver.make_response(
            json={
                'short_code': 'abc123',
                'short_link': 'https://short.ly/abc123',
            },
            status=201,
        )

    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 201
    data = response.json()
    assert data['short_code'] == 'abc123'
    assert data['short_link'] == 'https://short.ly/abc123'


async def test_create_link_missing_user_id(service_client):
    """Gateway returns 400 when x-user-id header is absent."""
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
    )
    assert response.status == 400


async def test_create_link_missing_body_field(service_client):
    """Gateway returns 400 when required field original_link is absent."""
    response = await service_client.post(
        '/links',
        json={},
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 400


async def test_create_link_upstream_400(service_client, mockserver):
    """Gateway forwards 400 from link_short back to the client."""

    @mockserver.handler('/link-short/links')
    def _mock_bad(_request):
        return mockserver.make_response(status=400)

    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 400


async def test_create_link_upstream_401(service_client, mockserver):
    """Gateway forwards 401 from link_short back to the client."""

    @mockserver.handler('/link-short/links')
    def _mock_unauth(_request):
        return mockserver.make_response(status=401)

    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 401


# DELETE /links/{short_code}


async def test_delete_link_ok(service_client, mockserver):
    """Gateway proxies DELETE /links/{short_code} to link_short."""

    @mockserver.handler('/link-short/links/abc123')
    def _mock_delete(request):
        assert request.method == 'DELETE'
        assert request.headers.get('x-user-id') == 'user-42'
        return mockserver.make_response(status=204)

    response = await service_client.delete(
        '/links/abc123',
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 204


async def test_delete_link_not_found(service_client, mockserver):
    """Gateway forwards 404 from link_short."""

    @mockserver.handler('/link-short/links/nope')
    def _mock_not_found(_request):
        return mockserver.make_response(status=404)

    response = await service_client.delete(
        '/links/nope',
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 404


# GET /{short_code}


async def test_redirect_ok(service_client, mockserver):
    """Gateway proxies GET /{short_code} and returns 302."""

    @mockserver.handler('/link-short/abc123')
    def _mock_redirect(request):
        assert request.method == 'GET'
        return mockserver.make_response(status=302)

    response = await service_client.get(
        '/abc123',
        headers={'x-user-id': 'user-42'},
        allow_redirects=False,
    )
    assert response.status == 302


async def test_redirect_not_found(service_client, mockserver):
    """Gateway forwards 404 when short_code doesn't exist."""

    @mockserver.handler('/link-short/nope')
    def _mock_not_found(_request):
        return mockserver.make_response(status=404)

    response = await service_client.get(
        '/nope',
        headers={'x-user-id': 'user-42'},
    )
    assert response.status == 404
