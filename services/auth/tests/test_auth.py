import pytest

pytest_plugins = ['pytest_userver.plugins.core']


@pytest.mark.asyncio
async def test_ping(service_client):
    response = await service_client.get('/ping')
    assert response.status == 200
