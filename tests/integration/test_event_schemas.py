import json
from pathlib import Path

import jsonschema
import pytest


ROOT = Path(__file__).parents[2]


@pytest.fixture
def envelope_schema():
    return json.loads(
        (ROOT / 'schemas/events/event_envelope.yaml').read_text(),
    )


@pytest.fixture
def user_registered_schema():
    return json.loads(
        (ROOT / 'schemas/events/auth_user_registered.yaml').read_text(),
    )


def valid_event():
    return {
        'event_id': 'event-1',
        'event_type': 'auth.user-registered',
        'event_version': 1,
        'occurred_at': '2026-11-29T17:00:00Z',
        'aggregate_type': 'user',
        'aggregate_id': 'user-1',
        'payload': {'user_id': 'user-1', 'email': 'user@example.com'},
    }


def test_event_envelope_requires_event_id(envelope_schema):
    event = valid_event()
    del event['event_id']

    with pytest.raises(jsonschema.ValidationError):
        jsonschema.validate(event, envelope_schema)


def test_user_registered_payload_rejects_password(user_registered_schema):
    payload = {'user_id': 'user-1', 'email': 'user@example.com', 'password': 'secret'}

    with pytest.raises(jsonschema.ValidationError):
        jsonschema.validate(payload, user_registered_schema)
