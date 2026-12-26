async def test_reserved_routes_take_priority_over_short_code(service_client, mockserver, auth_header):
    @mockserver.handler('/link-short/ping')
    def _mock_short_ping(_request):
        return mockserver.make_response(status=500)

    @mockserver.handler('/link-short/links')
    def _mock_short_links(_request):
        return mockserver.make_response(json={'links': []})

    @mockserver.handler('/link-short/ready')
    def _mock_short_ready(_request):
        return mockserver.make_response(status=200)

    @mockserver.handler('/auth-service/ready')
    def _mock_auth_ready(_request):
        return mockserver.make_response(status=200)

    @mockserver.handler('/auth-service/auth/me')
    def _mock_me(_request):
        return mockserver.make_response(
            json={'id': '2a', 'email': 'owner@example.com'},
        )

    ping = await service_client.get('/ping')
    assert ping.status == 200
    assert _mock_short_ping.times_called == 0

    ready = await service_client.get('/ready')
    assert ready.status == 200
    assert ready.text == 'ready'

    asset = await service_client.get('/assets/links.js')
    assert asset.status == 200
    assert 'application/javascript' in asset.headers['Content-Type']

    me = await service_client.get('/auth/me', headers=auth_header)
    assert me.status == 200
    assert me.json()['email'] == 'owner@example.com'

    unauth_links = await service_client.get('/links')
    assert unauth_links.status == 401
    assert _mock_short_links.times_called == 0

    links = await service_client.get('/links', headers=auth_header)
    assert links.status == 200
    assert _mock_short_links.times_called == 1
