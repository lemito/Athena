import handlers.hello_pb2_grpc as hello_services
import pytest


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
        config_vars['link-short-url'] = mockserver_info.url('link-short')

    return do_patch


@pytest.fixture
def grpc_service(grpc_channel, service_client):
    return hello_services.HelloServiceStub(grpc_channel)
