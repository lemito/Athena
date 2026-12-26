import asyncio
import datetime
import json
import os
import subprocess
import time
import uuid

import pytest
import requests


async def test_create_link_ok(service_client, auth_header):
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
        headers=auth_header,
    )
    assert response.status == 201
    data = response.json()
    assert 'short_code' in data
    assert 'short_link' in data
    assert data['short_code']
    assert data['short_link']


async def test_create_link_missing_authorization(service_client):
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/very/long/url'},
    )
    assert response.status == 401


async def test_management_rejects_invalid_tokens(service_client, make_auth_header):
    expired = make_auth_header(exp=1)['Authorization']
    valid = make_auth_header()['Authorization']
    prefix, signature = valid.rsplit('.', 1)
    tampered = f'Bearer {prefix}.{"A" if signature[0] != "A" else "B"}{signature[1:]}'
    for headers in (
        {'Authorization': 'Basic credentials'},
        {'Authorization': 'Bearer not-a-jwt'},
        {'Authorization': expired},
        {'Authorization': tampered},
    ):
        response = await service_client.post(
            '/links',
            json={'original_link': 'https://example.com/very/long/url'},
            headers=headers,
        )
        assert response.status == 401
        response = await service_client.get('/links', headers=headers)
        assert response.status == 401


async def test_x_user_id_header_does_not_authenticate_or_spoof(service_client, auth_header):
    response = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/owner-a'},
        headers={**auth_header, 'x-user-id': 'spoofed'},
    )
    assert response.status == 201

    other = await service_client.get('/links', headers={'x-user-id': 'test-user'})
    assert other.status == 401

    listed = await service_client.get('/links', headers=auth_header)
    assert listed.status == 200
    assert [row['original_link'] for row in listed.json()['links']] == [
        'https://example.com/owner-a',
    ]


async def test_create_link_empty_original_link(service_client, auth_header):
    response = await service_client.post(
        '/links',
        json={'original_link': ''},
        headers=auth_header,
    )
    assert response.status == 400


async def test_create_link_empty_body(service_client, auth_header):
    response = await service_client.post(
        '/links',
        json={},
        headers=auth_header,
    )
    assert response.status == 400


async def test_redirect_ok(service_client, auth_header):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/follow-me'},
        headers=auth_header,
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    response = await service_client.get(
        f'/{short_code}',
        allow_redirects=False,
    )
    assert response.status == 302
    assert response.headers['Location'] == 'https://example.com/follow-me'


async def test_redirect_not_found(service_client):
    response = await service_client.get(
        '/nonexistent',
        allow_redirects=False,
    )
    assert response.status == 404


async def test_delete_link_ok(service_client, auth_header):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/to-delete'},
        headers=auth_header,
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    response = await service_client.delete(
        f'/links/{short_code}',
        headers=auth_header,
    )
    assert response.status == 204


async def test_delete_link_missing_authorization(service_client):
    response = await service_client.delete('/links/somecode')
    assert response.status == 401


async def test_delete_link_not_found(service_client, auth_header):
    response = await service_client.delete(
        '/links/nonexistent',
        headers=auth_header,
    )
    assert response.status == 404


async def test_full_lifecycle(service_client, auth_header):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/lifecycle'},
        headers=auth_header,
    )
    assert create_resp.status == 201
    short_code = create_resp.json()['short_code']

    follow_resp = await service_client.get(
        f'/{short_code}',
        allow_redirects=False,
    )
    assert follow_resp.status == 302

    del_resp = await service_client.delete(
        f'/links/{short_code}',
        headers=auth_header,
    )
    assert del_resp.status == 204

    follow_again = await service_client.get(
        f'/{short_code}',
        allow_redirects=False,
    )
    assert follow_again.status == 404


async def test_disabled_link_returns_404_without_click_event(
    service_client, auth_header, _ydb_client,
):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/disabled'},
        headers=auth_header,
    )
    assert create_resp.status == 201
    code = create_resp.json()['short_code']

    _ydb_client.execute(
        f'UPDATE `links` SET disabled = true WHERE short_code = "{code}"u',
    )

    response = await service_client.get(f'/{code}', allow_redirects=False)
    assert response.status == 404
    events = _ydb_client.execute(
        f'SELECT event_id FROM `link_outbox` WHERE aggregate_id = "{code}"u',
    )[0].rows
    assert not events


async def test_deleted_link_code_stays_reserved(service_client, auth_header, _ydb_client):
    create_resp = await service_client.post(
        '/links',
        json={'original_link': 'https://example.com/reserved'},
        headers=auth_header,
    )
    assert create_resp.status == 201
    code = create_resp.json()['short_code']

    reserved = _ydb_client.execute(
        f'SELECT short_code FROM `link_codes` WHERE short_code = "{code}"u',
    )[0].rows
    assert reserved

    response = await service_client.delete(f'/links/{code}', headers=auth_header)
    assert response.status == 204

    reserved_after_delete = _ydb_client.execute(
        f'SELECT short_code FROM `link_codes` WHERE short_code = "{code}"u',
    )[0].rows
    assert reserved_after_delete
    links_after_delete = _ydb_client.execute(
        f'SELECT id FROM `links` WHERE short_code = "{code}"u',
    )[0].rows
    assert not links_after_delete


async def test_deleting_legacy_link_reserves_its_code(service_client, auth_header, _ydb_client):
    _ydb_client.execute(
        'INSERT INTO `links` (id, short_code, long_url, owner_id, clicks) '
        'VALUES ("legacy-id"u, "legacy-code"u, "https://example.com/legacy"u, "test-user"u, 0l)',
    )
    response = await service_client.delete('/links/legacy-code', headers=auth_header)
    assert response.status == 204
    reserved = _ydb_client.execute(
        'SELECT short_code FROM `link_codes` WHERE short_code = "legacy-code"u',
    )[0].rows
    assert reserved


async def test_links_list_has_stable_pages_for_owner(service_client, make_auth_header):
    mine = make_auth_header('list-owner')
    other = make_auth_header('list-other')
    for headers in (mine, mine, other):
        response = await service_client.post(
            '/links', json={'original_link': 'https://example.com/path'}, headers=headers,
        )
        assert response.status == 201

    response = await service_client.get('/links?limit=1', headers=mine)
    assert response.status == 200
    first = response.json()
    assert len(first['links']) == 1
    assert first['links'][0]['clicks'] == 0
    response = await service_client.get(
        '/links', params={'limit': 1, 'after': first['next_cursor']}, headers=mine,
    )
    assert response.status == 200
    second = response.json()
    assert len(second['links']) == 1
    assert second['links'][0]['short_code'] != first['links'][0]['short_code']
    assert 'next_cursor' not in second

    code = second['links'][0]['short_code']
    refused = await service_client.delete(f'/links/{code}', headers=other)
    assert refused.status == 404
    redirect = await service_client.get(f'/{code}', allow_redirects=False)
    assert redirect.status == 302
    assert redirect.headers['Location'] == 'https://example.com/path'


async def test_link_urls_must_be_absolute_http(service_client, auth_header):
    for url in ('/relative', 'ftp://example.com/', 'https:///example.com', 'https://bad host/'):
        response = await service_client.post(
            '/links', json={'original_link': url}, headers=auth_header,
        )
        assert response.status == 400


async def test_analytics_enforces_ownership_even_when_disabled(service_client, make_auth_header):
    owner = make_auth_header('analytics-owner')
    other = make_auth_header('analytics-other')
    created = await service_client.post(
        '/links', json={'original_link': 'https://example.com/analytics'}, headers=owner,
    )
    assert created.status == 201
    code = created.json()['short_code']
    path = f'/links/{code}/analytics?from=2026-12-01&to=2026-12-03'
    assert (await service_client.get(path, headers={'x-user-id': 'analytics-owner'})).status == 401
    assert (await service_client.get(path, headers=other)).status == 404
    assert (await service_client.get(path, headers=owner)).status == 503
    assert (await service_client.get('/links', headers=owner)).status == 200
    assert (await service_client.get(f'/{code}', allow_redirects=False)).status == 302
    assert (await service_client.delete(f'/links/{code}', headers=owner)).status == 204
    assert (await service_client.get(path, headers=owner)).status == 404


async def test_analytics_validates_calendar_dates_and_bounds(service_client, auth_header):
    created = await service_client.post(
        '/links', json={'original_link': 'https://example.com/periods'}, headers=auth_header,
    )
    assert created.status == 201
    path = f"/links/{created.json()['short_code']}/analytics"
    for start, end in (
        ('2026-02-30', '2026-03-01'), ('2026-02-29', '2026-03-01'),
        ('2026-12-01', '2026-12-01'), ('2026-12-02', '2026-12-01'),
        ('2026-01-01', '2026-04-02'), ('2026-1-01', '2026-01-02'),
        ('1969-12-31', '1970-01-01'), ('2026-01-01T00:00:00Z', '2026-01-02'),
    ):
        response = await service_client.get(path, params={'from': start, 'to': end}, headers=auth_header)
        assert response.status == 400, (start, end)
    for start, end in (('2026-01-01', '2026-04-01'), ('2024-02-29', '2024-03-01')):
        response = await service_client.get(path, params={'from': start, 'to': end}, headers=auth_header)
        assert response.status == 503, (start, end)


@pytest.mark.skipif(os.getenv('ATHENA_TEST_CLICKHOUSE') != '1', reason='requires isolated ClickHouse')
async def test_analytics_report_deduplicates_and_uses_utc_days(service_client, make_auth_header):
    owner = make_auth_header('report-owner')
    stranger = make_auth_header('report-stranger')
    created = await service_client.post(
        '/links', json={'original_link': 'https://example.com/report'}, headers=owner,
    )
    assert created.status == 201
    code = created.json()['short_code']
    today = datetime.datetime.now(datetime.timezone.utc).date()
    yesterday = today - datetime.timedelta(days=1)
    tomorrow = today + datetime.timedelta(days=1)
    events = [
        {'link_id': code, 'event_id': str(uuid.uuid4()), 'occurred_at': timestamp}
        for timestamp in (
            f'{yesterday} 23:59:59', f'{today} 00:00:00', f'{today} 00:00:01',
        )
    ]
    endpoint = os.getenv('ATHENA_TEST_CLICKHOUSE_HTTP', 'http://127.0.0.1:18123')

    def deliver(rows):
        result = requests.post(
            endpoint, params={'query': 'INSERT INTO athena.link_clicks FORMAT JSONEachRow'},
            data='\n'.join(json.dumps(row) for row in rows) + '\n', timeout=5,
        )
        result.raise_for_status()

    deliver([*events, events[1]])
    path = f'/links/{code}/analytics'
    period = {'from': str(yesterday), 'to': str(tomorrow)}
    for _ in range(2):
        response = await service_client.get(path, params=period, headers=owner)
        assert response.status == 200
        report = response.json()
        assert report['total'] == 3
        assert report['days'] == [
            {'date': str(yesterday), 'clicks': 1}, {'date': str(today), 'clicks': 2},
        ]
        assert report['coverage_start'].endswith('Z')
        deliver(events)
    response = await service_client.get(
        path, params={'from': str(today), 'to': str(tomorrow)}, headers=owner,
    )
    assert response.status == 200
    assert response.json()['total'] == 2
    assert (await service_client.get(path, params=period, headers=stranger)).status == 404
    assert (await service_client.delete(f'/links/{code}', headers=owner)).status == 204
    assert (await service_client.get(path, params=period, headers=owner)).status == 404


@pytest.mark.skipif(
    os.getenv('ATHENA_TEST_KAFKA') != '1' or os.getenv('ATHENA_TEST_CLICKHOUSE') != '1',
    reason='requires isolated Kafka and ClickHouse',
)
async def test_click_pipeline_recovery(service_client, auth_header, _ydb_client):
    from aiokafka import AIOKafkaConsumer, AIOKafkaProducer
    from aiokafka.admin import AIOKafkaAdminClient, NewTopic
    from aiokafka.errors import TopicAlreadyExistsError

    topic = 'athena.link.clicked.v1'
    broker = os.getenv('ATHENA_TEST_KAFKA_BROKER', '127.0.0.1:19092')
    admin = AIOKafkaAdminClient(bootstrap_servers=broker)
    await admin.start()
    try:
        await admin.create_topics([NewTopic(topic, num_partitions=1, replication_factor=1)])
    except TopicAlreadyExistsError:
        pass
    finally:
        await admin.close()

    created = await service_client.post(
        '/links', json={'original_link': 'https://example.com/pipeline'}, headers=auth_header,
    )
    assert created.status == 201
    code = created.json()['short_code']
    today = datetime.datetime.now(datetime.timezone.utc).date()
    period = {
        'from': str(today - datetime.timedelta(days=1)),
        'to': str(today + datetime.timedelta(days=2)),
    }
    report_path = f'/links/{code}/analytics'

    async def redirect(count):
        for _ in range(count):
            response = await service_client.get(f'/{code}', allow_redirects=False)
            assert response.status == 302

    async def caught_up(expected, *, analytics=True):
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            await service_client.run_task('periodic/athena-outbox')
            listed = await service_client.get('/links', headers=auth_header)
            assert listed.status == 200
            total = next(row['clicks'] for row in listed.json()['links'] if row['short_code'] == code)
            report = await service_client.get(report_path, params=period, headers=auth_header)
            if total == expected and (not analytics or (report.status == 200 and report.json()['total'] == expected)):
                return
            await asyncio.sleep(0.5)
        pytest.fail('click consumers did not catch up')

    await redirect(3)
    await caught_up(3)
    consumer = AIOKafkaConsumer(topic, bootstrap_servers=broker, group_id=None, auto_offset_reset='earliest')
    await consumer.start()
    try:
        deadline = time.monotonic() + 15
        original = None
        while original is None and time.monotonic() < deadline:
            batches = await consumer.getmany(timeout_ms=500)
            for records in batches.values():
                for record in records:
                    if record.key == code.encode():
                        original = record.value
                        break
        assert original is not None
    finally:
        await consumer.stop()

    producer = AIOKafkaProducer(bootstrap_servers=broker)
    await producer.start()
    try:
        await producer.send_and_wait(topic, key=code.encode(), value=original)
        invalid = await producer.send_and_wait(topic, key=code.encode(), value=b'{invalid-json')
    finally:
        await producer.stop()
    # Same key/partition: the new event is observed after the duplicate and poison message.
    await redirect(1)
    await caught_up(4)
    for table in ('link_event_quarantine', 'analytics_event_quarantine'):
        quarantined = _ydb_client.execute(
            f'SELECT reason FROM `{table}` WHERE topic = "{topic}"u '
            f'AND partition_id = {invalid.partition} AND message_offset = {invalid.offset}',
        )[0].rows
        assert quarantined

    expected = 4
    for variable, analytics in (('ATHENA_TEST_CLICKHOUSE_CONTAINER', False), ('ATHENA_TEST_KAFKA_CONTAINER', True)):
        container = os.getenv(variable)
        if not container:
            continue
        assert container.startswith('athena-dev-test-'), 'outage tests require a dedicated test container'
        subprocess.run(['docker', 'stop', '--timeout', '3', container], check=True, capture_output=True, timeout=15)
        try:
            assert (await service_client.get('/ready')).status == 200
            if analytics:
                await redirect(1)
                # Exercise an actual failed delivery before restoring the broker.
                await service_client.run_task('periodic/athena-outbox')
                await redirect(2)
            else:
                await redirect(3)
            expected += 3
            assert (await service_client.get('/links', headers=auth_header)).status == 200
            report = await service_client.get(report_path, params=period, headers=auth_header)
            if not analytics:
                assert report.status == 503
                await caught_up(expected, analytics=False)
            else:
                assert report.status == 200
                assert report.json()['total'] == expected - 3
                pending = _ydb_client.execute(
                    f'SELECT event_id FROM `link_outbox` WHERE aggregate_id = "{code}"u '
                    'AND published_at IS NULL',
                )[0].rows
                assert len(pending) == 3
        finally:
            subprocess.run(['docker', 'start', container], check=True, capture_output=True, timeout=15)
        await caught_up(expected)
