import json

import pytest


CONTENT = {'title': 'я' * 150, 'body': 'Текст', 'tags': ['личное']}


async def test_generated_notes_crud(service_client, mockserver, auth_header):
    stored = None

    @mockserver.handler('/yt/api/v4/start_transaction')
    def begin(request):
        assert request.method == 'POST'
        return mockserver.make_response(json={'transaction_id': 'test-transaction'})

    @mockserver.handler('/yt/api/v4/insert_rows')
    def insert(request):
        nonlocal stored
        assert request.method == 'PUT'
        stored = json.loads(request.get_data())
        assert stored['owner_id'] == 'notes-owner'
        return mockserver.make_response()

    @mockserver.handler('/yt/api/v4/commit_transaction')
    def commit(request):
        assert request.method == 'POST'
        return mockserver.make_response()

    @mockserver.handler('/yt/api/v4/abort_transaction')
    def abort(request):
        assert request.method == 'POST'
        return mockserver.make_response()

    @mockserver.handler('/yt/api/v4/lookup_rows')
    def lookup(_request):
        return mockserver.make_response(json.dumps(stored) + '\n')

    @mockserver.handler('/yt/api/v4/delete_rows')
    def delete(request):
        assert request.method == 'PUT'
        return mockserver.make_response()

    created = await service_client.post('/notes', headers=auth_header, json=CONTENT)
    assert created.status == 201
    assert created.headers['Cache-Control'] == 'no-store'
    note = created.json()
    assert note['title'] == CONTENT['title']  # maxLength counts Unicode code points.
    assert note['tags'] == CONTENT['tags']
    assert note['version'] == 1
    assert 'owner_id' not in note
    path = '/notes/' + note['id']
    fetched = await service_client.get(path, headers=auth_header)
    assert fetched.status == 200
    assert fetched.json() == note
    updated = await service_client.patch(path, headers=auth_header, json=dict(CONTENT, title='Edited', version=1))
    assert updated.status == 200
    assert updated.json()['version'] == 2
    conflict = await service_client.delete(path + '?version=1', headers=auth_header)
    assert conflict.status == 409
    removed = await service_client.delete(path + '?version=2', headers=auth_header)
    assert removed.status == 204
    assert removed.text == ''
    assert removed.headers['Cache-Control'] == 'no-store'
    assert commit.times_called == 3
    assert abort.times_called == 1


@pytest.mark.parametrize('body', [
    {'title': 'missing required fields'},
    dict(CONTENT, title=1),
    dict(CONTENT, extra='forbidden'),
    dict(CONTENT, title='я' * 201),
])
async def test_generated_body_validation(service_client, auth_header, body):
    response = await service_client.post('/notes', headers=auth_header, json=body)
    assert response.status == 400


async def test_direct_requests_still_require_bearer(service_client):
    response = await service_client.get('/notes', headers={'x-user-id': 'forged'})
    assert response.status == 401
    response = await service_client.post('/notes', json=CONTENT)
    assert response.status == 401


async def test_query_parsing_and_storage_failure(service_client, mockserver, auth_header):
    @mockserver.handler('/yt/api/v4/select_rows')
    def select(_request):
        return mockserver.make_response(status=503)

    response = await service_client.get('/notes?limit=invalid', headers=auth_header)
    assert response.status == 400
    assert select.times_called == 0
    response = await service_client.get('/notes?limit=5', headers=auth_header)
    assert response.status == 503
    assert response.json() == {'error': 'notes request failed'}
    assert response.headers['Cache-Control'] == 'no-store'


async def test_generated_readiness_route(service_client, mockserver):
    @mockserver.handler('/yt/api/v4/get')
    def state(_request):
        return mockserver.make_response(json={'value': 'mounted'})

    @mockserver.handler('/yt/api/v4/select_rows')
    def select(_request):
        return mockserver.make_response('')

    response = await service_client.get('/ready')
    assert response.status == 200
    assert state.times_called == 1
    assert select.times_called == 1


async def test_page_keeps_required_null_cursor(service_client, mockserver, auth_header):
    @mockserver.handler('/yt/api/v4/select_rows')
    def select(_request):
        return mockserver.make_response('')

    response = await service_client.get('/notes', headers=auth_header)
    assert response.status == 200
    assert response.json() == {'notes': [], 'cursor': None}


@pytest.mark.parametrize('status,body', [(200, 'invalid json'), (409, '{}'), (503, '{}')])
async def test_readiness_dependency_errors_are_unavailable(service_client, mockserver, status, body):
    @mockserver.handler('/yt/api/v4/get')
    def state(_request):
        return mockserver.make_response(body, status=status)

    response = await service_client.get('/ready')
    assert response.status == 503
