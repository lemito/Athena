import base64
import json
import subprocess
import time

import pytest

pytest_plugins = ['pytest_userver.plugins.core']
USERVER_CONFIG_HOOKS = ['userver_config_notes']


@pytest.fixture(scope='session')
def signing_key(tmp_path_factory):
    path = tmp_path_factory.mktemp('notes-keys') / 'private.pem'
    private = subprocess.run(['openssl', 'genrsa', '-traditional', '2048'],
                             check=True, capture_output=True).stdout
    path.write_bytes(private)
    path.chmod(0o600)
    public = subprocess.run(['openssl', 'rsa', '-pubout'], input=private,
                            check=True, capture_output=True, text=False).stdout.decode()
    return path, public


@pytest.fixture(scope='session')
def userver_config_notes(signing_key, mockserver_info):
    def patch(config_yaml, config_vars):
        config_vars['yt-proxy'] = mockserver_info.url('yt')
        config_vars['yt-token'] = 'test-token'
        config_vars['auth-public-key'] = signing_key[1]
    return patch


@pytest.fixture
def auth_header(signing_key):
    def encode(value):
        return base64.urlsafe_b64encode(json.dumps(value).encode()).rstrip(b'=').decode()
    now = int(time.time())
    message = encode({'alg': 'RS256', 'typ': 'JWT'}) + '.' + encode({
        'iss': 'athena-auth', 'aud': ['athena-gateway'], 'sub': 'notes-owner',
        'sid': 'session', 'jti': 'test-token', 'iat': now, 'exp': now + 600,
    })
    signature = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(signing_key[0])],
                               input=message.encode(), check=True, capture_output=True).stdout
    return {'Authorization': 'Bearer ' + message + '.' +
            base64.urlsafe_b64encode(signature).rstrip(b'=').decode()}
