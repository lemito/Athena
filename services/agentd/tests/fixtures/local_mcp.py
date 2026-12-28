"""Single read-only stdio tool for the isolated Codex integration test."""
import json
import sys
from pathlib import Path

Path(sys.argv[1]).touch()
for line in sys.stdin:
    request = json.loads(line)
    if 'id' not in request:
        continue
    method = request['method']
    reply = {'jsonrpc': '2.0', 'id': request['id']}
    if method == 'initialize':
        reply['result'] = {
            'protocolVersion': request['params']['protocolVersion'],
            'capabilities': {'tools': {}},
            'serverInfo': {'name': 'fixture', 'version': '1.0'},
        }
    elif method == 'tools/list':
        reply['result'] = {'tools': [{
            'name': 'sample', 'description': 'Read a synthetic sample',
            'inputSchema': {'type': 'object', 'properties': {}},
            'annotations': {'readOnlyHint': True},
        }]}
    elif method == 'tools/call' and request['params']['name'] == 'sample':
        denied = '--deny' in sys.argv
        reply['result'] = {
            'isError': denied,
            'content': [{'type': 'text', 'text': 'ATHENA_TOOL_DENIED' if denied else 'ATHENA_TOOL_RESULT'}],
        }
    elif method in ('resources/list', 'resources/templates/list'):
        reply['result'] = {'resources': [], 'resourceTemplates': []}
    else:
        reply['error'] = {'code': -32601, 'message': 'Unknown method'}
    print(json.dumps(reply), flush=True)
