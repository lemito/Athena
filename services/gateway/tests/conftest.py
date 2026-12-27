import base64
import json
import subprocess
import tempfile
from pathlib import Path

import handlers.hello_pb2_grpc as hello_services
import pytest


_PRIVATE_KEY = None


pytest_plugins = [
    'pytest_userver.plugins.core',
    'pytest_userver.plugins.grpc',
]

USERVER_CONFIG_HOOKS = ['userver_config_gateway_client']


@pytest.fixture(scope='session')
def userver_config_gateway_client(mockserver_info):
    """Point gateway-client at the mockserver so tests can intercept
    outgoing requests to link_short."""
    def do_patch(config_yaml, config_vars):
        config_vars['web-dir'] = str(Path(__file__).resolve().parents[1] / 'web')
        config_vars['auth-url'] = mockserver_info.url('auth-service')
        config_vars['agenthub-url'] = mockserver_info.url('agenthub-service')
        config_vars['bookkeeper-url'] = mockserver_info.url('bookkeeper-service')
        config_vars['link-short-url'] = mockserver_info.url('link-short')
        global _PRIVATE_KEY
        private_key = subprocess.run(
            ['openssl', 'genrsa', '-traditional', '2048'],
            check=True,
            capture_output=True,
            text=True,
        ).stdout
        public_key = subprocess.run(
            ['openssl', 'rsa', '-pubout'],
            check=True,
            input=private_key,
            capture_output=True,
            text=True,
        ).stdout
        _PRIVATE_KEY = private_key
        config_vars['auth-public-key'] = public_key

    return do_patch


@pytest.fixture
def auth_header():
    header = {'alg': 'RS256', 'typ': 'JWT'}
    payload = {
        'iss': 'athena-auth',
        'aud': ['athena-gateway'],
        'sub': '2a',
        'sid': 'session-42',
        'jti': 'token-42',
        'iat': 1_700_000_000,
        'exp': 4_000_000_000,
    }

    def encode(value):
        return base64.urlsafe_b64encode(
            json.dumps(value, separators=(',', ':')).encode(),
        ).rstrip(b'=').decode()

    signing_input = f'{encode(header)}.{encode(payload)}'
    assert _PRIVATE_KEY is not None
    with tempfile.NamedTemporaryFile(mode='w+', delete=True) as key_file:
        key_file.write(_PRIVATE_KEY)
        key_file.flush()
        signature = subprocess.run(
            ['openssl', 'dgst', '-sha256', '-sign', key_file.name],
            input=signing_input.encode(),
            check=True,
            capture_output=True,
        ).stdout

    token = (
        f'{signing_input}.'
        f'{base64.urlsafe_b64encode(signature).rstrip(b"=").decode()}'
    )
    return {'Authorization': f'Bearer {token}'}


@pytest.fixture
def grpc_service(grpc_channel, service_client):
    return hello_services.HelloServiceStub(grpc_channel)
