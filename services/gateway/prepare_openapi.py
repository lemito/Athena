"""Keep bearer auth in the public spec and delegate it to userver auth middleware."""

from pathlib import Path
import re
import sys

import yaml


def prepare(schema, components, *, merged=False):
    # Chaotic only translates HTTP Digest. Fail closed if the policy changes.
    bearer = schema['components']['securitySchemes']['bearerAuth']
    if bearer['type'] != 'http' or bearer['scheme'] != 'bearer' or 'security' in schema:
        raise ValueError('Expected per-operation HTTP bearer auth')

    for path, operations in schema['paths'].items():
        for method, operation in operations.items():
            slug = path.strip('/').replace('/', '-').replace('{', '').replace('}', '')
            if 'operationId' in operation:
                name = 'handler-' + re.sub(r'([A-Z])', r'-\1', operation['operationId']).replace('_', '-').lower().lstrip('-')
            else:
                name = f'handler-{slug}-{method}'
            handler = components[name]
            if merged and (handler.get('path') != path or handler.get('method') != method.upper()):
                raise ValueError(f'Incorrect generated route for {method} {path}')
            security = operation.pop('security', [])
            if (path, method) == ('/{short_code}', 'get'):
                if security or 'auth' in handler:
                    raise ValueError('The redirect must remain public')
            elif (security not in ([{'bearerAuth': []}], [{'bearerAuth': [], 'deviceToken': []}])
                  or handler.get('auth') != {'types': ['jwt']}):
                raise ValueError(f'Missing JWT protection for {method} {path}')
            if security == [{'bearerAuth': [], 'deviceToken': []}]:
                if schema['components']['securitySchemes']['deviceToken'] != {
                        'type': 'apiKey', 'in': 'header', 'name': 'X-Device-Token'}:
                    raise ValueError('Unexpected device token scheme')
                operation.setdefault('parameters', []).append({
                    'in': 'header', 'name': 'X-Device-Token', 'required': False,
                    'schema': {'type': 'string'},
                })
    return schema


if __name__ == '__main__':
    source, config = map(Path, sys.argv[1:3])
    check_merged = sys.argv[3] == '--check-merged'
    output = None if check_merged else Path(sys.argv[3])
    components = yaml.safe_load(config.read_text())['components_manager']['components']
    result = prepare(yaml.safe_load(source.read_text()), components, merged=check_merged)
    if check_merged:
        sys.exit(0)
    content = yaml.safe_dump(result, sort_keys=False)
    if not output.exists() or output.read_text() != content:
        output.write_text(content)
