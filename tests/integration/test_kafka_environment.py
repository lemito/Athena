import os
import socket

import pytest


@pytest.mark.skipif(os.getenv('ATHENA_TEST_KAFKA') != '1', reason='Kafka opt-in required')
def test_kafka_bootstrap_endpoint_is_reachable():
    bootstrap = os.getenv('ATHENA_TEST_KAFKA_BROKER', '127.0.0.1:19092')
    host, port = bootstrap.rsplit(':', 1)

    with socket.create_connection((host, int(port)), timeout=2):
        pass
