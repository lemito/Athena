import os
import socket


def test_kafka_bootstrap_endpoint_is_reachable():
    bootstrap = os.getenv('KAFKA_BOOTSTRAP_SERVERS', '127.0.0.1:9092')
    host, port = bootstrap.rsplit(':', 1)

    with socket.create_connection((host, int(port)), timeout=2):
        pass
