import pytest


NOTE = {'id': '1' * 32, 'title': 'Заметка', 'body': 'Текст', 'tags': ['личное'],
        'created_at': 1, 'updated_at': 1, 'version': 1}
CONTENT = {key: NOTE[key] for key in ('title', 'body', 'tags')}


@pytest.mark.parametrize('method,path,payload,status,body', [
    ('GET', '/notes?limit=5&tag=personal', None, 200, {'notes': [NOTE], 'cursor': None}),
    ('GET', '/notes/' + NOTE['id'], None, 200, NOTE),
    ('POST', '/notes', CONTENT, 201, NOTE),
    ('PATCH', '/notes/' + NOTE['id'], dict(CONTENT, version=1), 200, NOTE),
    ('DELETE', '/notes/' + NOTE['id'] + '?version=1', None, 204, None),
    ('POST', '/notes/search', {'query': 'Текст'}, 200, {'notes': [NOTE], 'cursor': None}),
])
async def test_generated_notes_routes(service_client, mockserver, auth_header,
                                     method, path, payload, status, body):
    route = path.partition('?')[0]

    @mockserver.handler('/bookkeeper-service' + route)
    def upstream(request):
        assert request.method == method
        assert request.headers['Authorization'] == auth_header['Authorization']
        assert 'x-user-id' not in request.headers
        assert not request.headers.get('Cookie')
        if payload is not None:
            expected = dict(payload)
            if route == '/notes/search':
                expected['limit'] = 20
            assert request.json == expected
        if method == 'DELETE':
            assert request.query['version'] == '1'
        if route == '/notes' and method == 'GET':
            assert request.query == {'limit': '5', 'tag': 'personal'}
        return mockserver.make_response(status=status, json=body) if body is not None else mockserver.make_response(status=status)

    response = await service_client.request(
        method, path, headers=dict(auth_header, **{'x-user-id': 'forged', 'Cookie': 'private=value'}),
        **({'json': payload} if payload is not None else {}),
    )
    assert response.status == status
    assert response.headers['Cache-Control'] == 'no-store'
    if status == 204:
        assert response.text == ''
    else:
        assert response.json() == body
    assert upstream.times_called == 1


@pytest.mark.parametrize('status', [400, 401, 404, 409, 503])
async def test_notes_error_response(service_client, mockserver, auth_header, status):
    @mockserver.handler('/bookkeeper-service/notes')
    def upstream(_request):
        return mockserver.make_response(status=status, json={'error': 'notes request failed'})

    response = await service_client.get('/notes', headers=auth_header)
    assert response.status == status
    assert response.json() == {'error': 'notes request failed'}
    assert response.headers['Cache-Control'] == 'no-store'


async def test_notes_invalid_body_is_not_forwarded(service_client, mockserver, auth_header):
    @mockserver.handler('/bookkeeper-service/notes')
    def upstream(_request):
        return mockserver.make_response(status=500)

    response = await service_client.post('/notes', headers=auth_header, json={'title': 'missing fields'})
    assert response.status == 400
    assert upstream.times_called == 0
