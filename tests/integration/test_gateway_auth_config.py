"""Check the build-only Chaotic schema without starting a service."""

from pathlib import Path
import runpy

import pytest
import yaml

ROOT = Path(__file__).resolve().parents[2]
GATEWAY = ROOT / 'services/gateway'
prepare = runpy.run_path(str(GATEWAY / 'prepare_openapi.py'))['prepare']


@pytest.fixture
def inputs():
    schema = yaml.safe_load((ROOT / 'schemas/gateway/openapi.yaml').read_text())
    config = yaml.safe_load((GATEWAY / 'configs/static_config.yaml').read_text())
    return schema, config['components_manager']['components']


def test_auth_policy_matches_public_contract(inputs):
    schema, components = inputs
    assert schema['paths']['/links']['get']['security'] == [{'bearerAuth': []}]
    projected = prepare(schema, components)
    assert all('security' not in op for path in projected['paths'].values() for op in path.values())


@pytest.mark.parametrize('name', ['handler-links-get', 'handler-links-post', 'handler-links-short_code-delete'])
def test_gateway_rejects_missing_checker(inputs, name):
    schema, components = inputs
    del components[name]['auth']
    with pytest.raises(ValueError, match='Missing JWT protection'):
        prepare(schema, components)


def test_gateway_rejects_missing_security_requirement(inputs):
    schema, components = inputs
    del schema['paths']['/links']['post']['security']
    with pytest.raises(ValueError, match='Missing JWT protection'):
        prepare(schema, components)


def test_gateway_preserves_public_redirect(inputs):
    schema, components = inputs
    components['handler-short_code-get']['auth'] = {'types': ['jwt']}
    with pytest.raises(ValueError, match='redirect must remain public'):
        prepare(schema, components)


def test_registration_mode_fails_closed_and_is_profiled():
    config = yaml.safe_load((GATEWAY / 'configs/static_config.yaml').read_text())
    components = config['components_manager']['components']
    assert components['handler-auth-proxy']['registration-mode'] == '$registration-mode'

    config_vars = yaml.safe_load((GATEWAY / 'configs/config_vars.yaml').read_text())
    assert config_vars['registration-mode#env'] == 'ATHENA_REGISTRATION_MODE'
    assert config_vars['registration-mode#fallback'] == 'closed'

    for name, expected in (('compose.yaml', 'invite'), ('compose.https.yaml', 'invite')):
        text = (ROOT / name).read_text()
        assert 'ATHENA_REGISTRATION_ENABLED' not in text
        assert f'ATHENA_REGISTRATION_MODE: ${{ATHENA_REGISTRATION_MODE:-{expected}}}' in text


def test_internal_link_contract_reverifies_bearer_token():
    schema = yaml.safe_load((ROOT / 'schemas/link_shortner/openapi.yaml').read_text())
    assert 'x-user-id' not in (ROOT / 'schemas/link_shortner/openapi.yaml').read_text()
    for path, methods in schema['paths'].items():
        for method, operation in methods.items():
            headers = [
                parameter for parameter in operation.get('parameters', [])
                if parameter['in'] == 'header'
            ]
            if (path, method) in {
                ('/links', 'get'), ('/links', 'post'),
                ('/links/{short_code}', 'delete'),
                ('/links/{short_code}/analytics', 'get'),
            }:
                assert headers == [{
                    'in': 'header',
                    'name': 'Authorization',
                    'required': False,
                    'description': 'Bearer access token; link_short re-verifies it before using the subject.',
                    'schema': {'type': 'string'},
                }]
            else:
                assert not headers

    config_vars = yaml.safe_load((ROOT / 'services/link_short/configs/config_vars.yaml').read_text())
    assert config_vars['auth-public-key#env'] == 'ATHENA_AUTH_PUBLIC_KEY'
    assert config_vars['auth-issuer'] == 'athena-auth'
    assert config_vars['auth-audience'] == 'athena-gateway'

    compose_text = (ROOT / 'compose.yaml').read_text()
    link_short = yaml.safe_load(compose_text)['services']['link_short']
    assert 'ATHENA_AUTH_PUBLIC_KEY' in link_short['environment']


def test_proxy_removes_identity_header_and_limits_auth_routes():
    text = (ROOT / 'deploy/envoy/envoy.yaml').read_text()
    envoy = yaml.safe_load(text)
    virtual_host = envoy['static_resources']['listeners'][0]['filter_chains'][0][
        'filters'][0]['typed_config']['route_config']['virtual_hosts'][0]
    assert 'x-user-id' in virtual_host['request_headers_to_remove']
    limited_paths = {
        route['match'].get('path')
        for route in virtual_host['routes']
        if 'typed_per_filter_config' in route
    }
    assert {'/auth/register', '/auth/login', '/auth/refresh'} <= limited_paths



@pytest.fixture
def merged_inputs(inputs):
    schema, components = inputs
    for path, operations in schema['paths'].items():
        for method in operations:
            slug = path.strip('/').replace('/', '-').replace('{', '').replace('}', '')
            components[f'handler-{slug}-{method}'].update(path=path, method=method.upper())
    return schema, components


def test_generated_routes_match_contract(merged_inputs):
    prepare(*merged_inputs, merged=True)


@pytest.mark.parametrize('field,value', [('path', '/public'), ('method', 'GET')])
def test_rejects_incorrect_generated_route(merged_inputs, field, value):
    schema, components = merged_inputs
    components['handler-links-post'][field] = value
    with pytest.raises(ValueError, match='Incorrect generated route'):
        prepare(schema, components, merged=True)


def test_rejects_unprotected_generated_management_route(merged_inputs):
    schema, components = merged_inputs
    del components['handler-links-post']['auth']
    with pytest.raises(ValueError, match='Missing JWT protection'):
        prepare(schema, components, merged=True)


@pytest.fixture
def agenthub_inputs():
    schema = yaml.safe_load((ROOT / 'schemas/agenthub/openapi.yaml').read_text())
    config = yaml.safe_load((GATEWAY / 'configs/static_config.yaml').read_text())
    return schema, config['components_manager']['components']


def test_notes_routes_are_generated_from_public_contract(inputs):
    schema, components = inputs
    projected = prepare(schema, components)
    assert {'/notes', '/notes/{id}', '/notes/search'} <= projected['paths'].keys()
    for path in ('/notes', '/notes/{id}', '/notes/search'):
        for operation in projected['paths'][path].values():
            for response in operation['responses'].values():
                assert 'Cache-Control' in response['headers']
                assert 'Location' not in response['headers']
    redirect = projected['paths']['/{short_code}']['get']['responses']['302']
    assert 'Location' in redirect['headers']


def test_agenthub_keeps_typed_device_token(agenthub_inputs):
    schema, components = agenthub_inputs
    projected = prepare(schema, components)
    for path in ('/api/v1/sessions', '/api/v1/sessions/{session}/events'):
        headers = [p['name'] for p in projected['paths'][path]['post']['parameters'] if p['in'] == 'header']
        assert headers == ['X-Device-Token']


@pytest.mark.parametrize('name', [
    'handler-list-devices', 'handler-register-device', 'handler-revoke-device',
    'handler-list-sessions', 'handler-create-session', 'handler-list-events', 'handler-append-event',
])
def test_agenthub_rejects_missing_gateway_checker(agenthub_inputs, name):
    schema, components = agenthub_inputs
    del components[name]['auth']
    with pytest.raises(ValueError, match='Missing JWT protection'):
        prepare(schema, components)


def test_internal_codegen_preserves_public_security():
    project = runpy.run_path(str(ROOT / 'cmake/prepare_openapi.py'))['prepare']
    for name in ('bookkeeper', 'agenthub', 'workspace'):
        public = yaml.safe_load((ROOT / f'schemas/{name}/openapi.yaml').read_text())
        generated = project(public)
        for path, operations in public['paths'].items():
            for method, operation in operations.items():
                if not operation.get('security'):
                    continue
                assert operation['security'][0]['bearerAuth'] == []
                projected = generated['paths'][path][method]
                assert 'security' not in projected
                assert any(p.get('in') == 'header' and p['name'] == 'Authorization'
                           for p in projected['parameters'])
