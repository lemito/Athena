import pytest


SESSION = '1' * 32
EVENT = {'id': '2' * 32, 'sequence': 1, 'kind': 'message', 'payload': {'text': 'event'}}


@pytest.mark.parametrize('status', [200, 201, 400, 401, 403, 404, 409, 413, 503])
async def test_agenthub_proxy(service_client, mockserver, auth_header, status):
    body = {'id': EVENT['id'], 'sequence': 1} if status < 400 else {'code': 'test'}

    @mockserver.handler(f'/agenthub-service/api/v1/sessions/{SESSION}/events')
    def events(request):
        assert request.method == 'POST'
        assert request.headers['Authorization'] == auth_header['Authorization']
        assert request.headers['X-Device-Token'] == 'device-test-token'
        assert request.headers['Content-Type'] == 'application/json'
        assert 'x-user-id' not in request.headers
        assert not request.headers.get('Cookie')
        assert request.json == EVENT
        return mockserver.make_response(status=status, json=body)

    response = await service_client.post(
        f'/api/v1/sessions/{SESSION}/events',
        headers=dict(auth_header, **{
            'X-Device-Token': 'device-test-token', 'x-user-id': 'forged', 'Cookie': 'secret=value',
        }),
        json=EVENT,
    )
    assert response.status == status
    assert response.json() == body
    assert response.headers['Cache-Control'] == 'no-store'
    assert events.times_called == 1


async def test_agenthub_proxy_requires_bearer(service_client, mockserver):
    @mockserver.handler('/agenthub-service/api/v1/devices')
    def devices(_request):
        return mockserver.make_response(json={'items': [], 'next_after': ''})

    response = await service_client.get('/api/v1/devices', headers={'x-user-id': 'forged'})
    assert response.status == 401
    assert devices.times_called == 0


@pytest.mark.parametrize('body', [
    {'payload': {'text': 'missing required fields'}},
    dict(EVENT, payload=None),
    dict(EVENT, payload=[]),
    dict(EVENT, payload='text'),
    dict(EVENT, sequence='invalid'),
    dict(EVENT, kind='unknown'),
    dict(EVENT, extra='forbidden'),
])
async def test_agenthub_rejects_invalid_typed_body(service_client, mockserver, auth_header, body):
    @mockserver.handler(f'/agenthub-service/api/v1/sessions/{SESSION}/events')
    def events(_request):
        return mockserver.make_response(status=500)

    response = await service_client.post(
        f'/api/v1/sessions/{SESSION}/events', headers=auth_header, json=body,
    )
    assert response.status == 400
    assert events.times_called == 0


async def test_agenthub_delete_has_no_response_body(service_client, mockserver, auth_header):
    @mockserver.handler(f'/agenthub-service/api/v1/devices/{SESSION}')
    def device(request):
        assert request.method == 'DELETE'
        return mockserver.make_response(status=204)

    response = await service_client.delete(f'/api/v1/devices/{SESSION}', headers=auth_header)
    assert response.status == 204
    assert response.text == ''
    assert response.headers['Cache-Control'] == 'no-store'
    assert device.times_called == 1


async def test_agenthub_list_preserves_cursor(service_client, mockserver, auth_header):
    @mockserver.handler('/agenthub-service/api/v1/sessions')
    def sessions(request):
        assert request.method == 'GET'
        assert request.query['after'] == SESSION
        return mockserver.make_response(json={'items': [], 'next_after': ''})

    response = await service_client.get('/api/v1/sessions?after=' + SESSION, headers=auth_header)
    assert response.status == 200
    assert response.json() == {'items': [], 'next_after': ''}
    assert sessions.times_called == 1


@pytest.mark.parametrize('body', [{'unexpected': 'invalid upstream reply'}, None])
async def test_agenthub_invalid_upstream_reply(service_client, mockserver, auth_header, body):
    @mockserver.handler('/agenthub-service/api/v1/devices')
    def devices(_request):
        return mockserver.make_response(status=502) if body is None else mockserver.make_response(json=body)

    response = await service_client.get('/api/v1/devices', headers=auth_header)
    assert response.status == 503
    assert response.json() == {'code': 'unavailable'}
    assert response.headers['Cache-Control'] == 'no-store'
