import pytest


# POST /links


async def test_create_link_ok(service_client, mockserver, auth_header):
    """Gateway proxies POST /links to link_short and returns 201."""

    @mockserver.handler('/link-short/links')
    def _mock_create(request):
        assert request.method == 'POST'
        assert request.headers.get('x-user-id') == '2a'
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
        headers=auth_header,
    )
    assert response.status == 201
    data = response.json()
    assert data['short_code'] == 'abc123'
    assert data['short_link'] == 'https://short.ly/abc123'


async def test_create_link_missing_authorization(service_client):
    """Gateway rejects requests without a bearer token."""
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
    )
    assert response.status == 401


async def test_create_link_missing_body_field(service_client, auth_header):
    """Gateway returns 400 when required field original_link is absent."""
    response = await service_client.post(
        '/links',
        json={},
        headers=auth_header,
    )
    assert response.status == 400


async def test_create_link_upstream_400(service_client, mockserver, auth_header):
    """Gateway forwards 400 from link_short back to the client."""

    @mockserver.handler('/link-short/links')
    def _mock_bad(_request):
        return mockserver.make_response(status=400)

    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers=auth_header,
    )
    assert response.status == 400


async def test_create_link_upstream_401(service_client, mockserver, auth_header):
    """Gateway forwards 401 from link_short back to the client."""

    @mockserver.handler('/link-short/links')
    def _mock_unauth(_request):
        return mockserver.make_response(status=401)

    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers=auth_header,
    )
    assert response.status == 401


# DELETE /links/{short_code}


async def test_delete_link_ok(service_client, mockserver, auth_header):
    """Gateway proxies DELETE /links/{short_code} to link_short."""

    @mockserver.handler('/link-short/links/abc123')
    def _mock_delete(request):
        assert request.method == 'DELETE'
        assert request.headers.get('x-user-id') == '2a'
        return mockserver.make_response(status=204)

    response = await service_client.delete(
        '/links/abc123',
        headers=auth_header,
    )
    assert response.status == 204


async def test_delete_link_not_found(service_client, mockserver, auth_header):
    """Gateway forwards 404 from link_short."""

    @mockserver.handler('/link-short/links/nope')
    def _mock_not_found(_request):
        return mockserver.make_response(status=404)

    response = await service_client.delete(
        '/links/nope',
        headers=auth_header,
    )
    assert response.status == 404


# GET /{short_code}


async def test_redirect_ok(service_client, mockserver, auth_header):
    """Gateway proxies GET /{short_code} and returns 302."""

    @mockserver.handler('/link-short/abc123')
    def _mock_redirect(request):
        assert request.method == 'GET'
        return mockserver.make_response(status=302)

    response = await service_client.get(
        '/abc123',
        headers=auth_header,
        allow_redirects=False,
    )
    assert response.status == 302


async def test_redirect_not_found(service_client, mockserver, auth_header):
    """Gateway forwards 404 when short_code doesn't exist."""

    @mockserver.handler('/link-short/nope')
    def _mock_not_found(_request):
        return mockserver.make_response(status=404)

    response = await service_client.get(
        '/nope',
        headers=auth_header,
    )
    assert response.status == 404
