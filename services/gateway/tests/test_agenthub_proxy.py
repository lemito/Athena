import pytest


@pytest.mark.parametrize('status', [200, 201, 400, 403, 404, 409, 413, 503])
async def test_agenthub_proxy(service_client, mockserver, auth_header, status):
    @mockserver.handler('/agenthub-service/api/v1/sessions/session/events')
    def events(request):
        assert request.method == 'POST'
        assert request.headers['Authorization'] == auth_header['Authorization']
        assert request.headers['X-Device-Token'] == 'device-test-token'
        assert 'x-user-id' not in request.headers
        assert request.json == {'payload': {'text': 'event'}}
        return mockserver.make_response(status=status, json={'code': 'test'})

    response = await service_client.post(
        '/api/v1/sessions/session/events',
        headers=dict(auth_header, **{'X-Device-Token': 'device-test-token', 'x-user-id': 'forged'}),
        json={'payload': {'text': 'event'}},
    )
    assert response.status == status
    assert response.headers['Cache-Control'] == 'no-store'
    assert events.times_called == 1


async def test_agenthub_proxy_requires_bearer(service_client, mockserver):
    @mockserver.handler('/agenthub-service/api/v1/devices')
    def devices(_request):
        return mockserver.make_response(json={'items': []})

    response = await service_client.get('/api/v1/devices', headers={'x-user-id': 'forged'})
    assert response.status == 401
    assert devices.times_called == 0
