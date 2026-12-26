# POST /links


async def test_create_link_ok(service_client, mockserver, auth_header):
    """Gateway proxies POST /links to link_short and returns 201."""

    @mockserver.handler('/link-short/links')
    def _mock_create(request):
        assert request.method == 'POST'
        assert request.headers.get('Authorization') == auth_header['Authorization']
        assert 'x-user-id' not in request.headers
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
        headers={**auth_header, 'x-user-id': 'spoofed'},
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
        assert request.headers.get('Authorization') == auth_header['Authorization']
        assert 'x-user-id' not in request.headers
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


async def test_redirect_ok(service_client, mockserver):
    destination = 'https://example.com/destination'

    @mockserver.handler('/link-short/abc123')
    def _mock_redirect(request):
        assert request.method == 'GET'
        assert 'x-user-id' not in request.headers
        assert 'Authorization' not in request.headers
        return mockserver.make_response(status=302, headers={'Location': destination})

    response = await service_client.get('/abc123', allow_redirects=False)
    assert response.status == 302
    assert response.headers['Location'] == destination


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


async def test_redirect_unavailable_is_forwarded(service_client, mockserver):
    @mockserver.handler('/link-short/retry')
    def _mock_error(_request):
        return mockserver.make_response(status=503)

    response = await service_client.get('/retry', allow_redirects=False)
    assert response.status == 503
    assert _mock_error.times_called == 1


async def test_browser_login_returns_refresh_cookie(service_client, mockserver):
    @mockserver.handler('/auth-service/auth/login')
    def _mock_login(_request):
        return mockserver.make_response(
            status=200, json={'access_token': 'access-test', 'refresh_token': 'refresh-test'},
        )

    response = await service_client.post(
        '/auth/login',
        headers={'Origin': 'http://localhost:8082'},
        json={'email': 'test@example.com', 'password': 'test-password'},
    )
    assert response.status == 200
    assert response.json() == {'access_token': 'access-test'}
    cookie = response.headers['Set-Cookie']
    assert '__Secure-athena-refresh=refresh-test' in cookie
    assert 'HttpOnly' in cookie
    assert 'Secure' in cookie
    assert 'SameSite=Strict' in cookie


async def test_browser_refresh_rejects_cross_origin(service_client):
    response = await service_client.post(
        '/auth/refresh',
        headers={
            'Origin': 'https://unrelated.example',
            'Cookie': '__Secure-athena-refresh=refresh-test',
        },
        json={},
    )
    assert response.status == 403


async def test_list_links_uses_authenticated_subject(service_client, mockserver, auth_header):
    @mockserver.handler('/link-short/links')
    def _mock_list(request):
        assert request.method == 'GET'
        assert request.headers['Authorization'] == auth_header['Authorization']
        assert 'x-user-id' not in request.headers
        return mockserver.make_response(json={'links': []})

    response = await service_client.get('/links', headers={**auth_header, 'x-user-id': 'spoofed'})
    assert response.status == 200
    assert response.json()['links'] == []
    assert _mock_list.times_called == 1


async def test_management_rejects_spoofed_identity(service_client):
    headers = {'x-user-id': '2a'}
    assert (await service_client.get('/links', headers=headers)).status == 401
    assert (await service_client.delete('/links/abc123', headers=headers)).status == 401
    headers['Authorization'] = 'Bearer invalid'
    assert (await service_client.get('/links', headers=headers)).status == 401


async def test_analytics_requires_bearer(service_client):
    response = await service_client.get(
        '/links/abc123/analytics?from=2026-12-01&to=2026-12-03',
        headers={'x-user-id': '2a'},
    )
    assert response.status == 401


async def test_analytics_forwards_bearer_and_period(service_client, mockserver, auth_header):
    report = {
        'total': 3,
        'days': [{'date': '2026-12-01', 'clicks': 2}, {'date': '2026-12-02', 'clicks': 1}],
        'coverage_start': '2026-12-01T00:00:00Z',
    }

    @mockserver.handler('/link-short/links/abc123/analytics')
    def _mock_analytics(request):
        assert request.method == 'GET'
        assert request.headers['Authorization'] == auth_header['Authorization']
        assert 'x-user-id' not in request.headers
        assert request.query['from'] == '2026-12-01'
        assert request.query['to'] == '2026-12-03'
        return mockserver.make_response(json=report)

    response = await service_client.get(
        '/links/abc123/analytics?from=2026-12-01&to=2026-12-03',
        headers={**auth_header, 'x-user-id': 'spoofed'},
    )
    assert response.status == 200
    assert response.json() == report
    assert _mock_analytics.times_called == 1
