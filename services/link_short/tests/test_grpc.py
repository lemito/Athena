import sys

import pytest

import link_shortner_pb2 as link_shortner_protos
import link_shortner_pb2_grpc as link_shortner_services

async def test_grpc_client_mock_say_hello(service_client, grpc_mockserver):
    @grpc_mockserver(link_shortner_services.LinkShortenerServicer.CreateLink)
    