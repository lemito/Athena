"""Project bearer/device security into typed headers for chaotic-openapi.

The public contracts retain their security requirements. Services validate the
credentials themselves; gateway additionally uses native JWT middleware.
"""
from copy import deepcopy
from pathlib import Path
import sys

import yaml


def prepare(schema):
    schema = deepcopy(schema)
    if 'security' in schema:
        raise ValueError('Expected explicit per-operation security')
    schemes = schema.get('components', {}).get('securitySchemes', {})
    for path, operations in schema['paths'].items():
        for method, operation in operations.items():
            if method not in {'get', 'post', 'patch', 'delete', 'put', 'head', 'options'}:
                continue
            requirements = operation.pop('security', [])
            if not requirements:
                continue
            if len(requirements) != 1 or 'bearerAuth' not in requirements[0]:
                raise ValueError(f'Unexpected security for {method} {path}')
            for name, scopes in requirements[0].items():
                scheme = schemes[name]
                if scopes:
                    raise ValueError('Unexpected security scopes')
                if name == 'bearerAuth' and scheme['type'] == 'http' and scheme['scheme'] == 'bearer':
                    header = 'Authorization'
                elif name == 'deviceToken' and scheme == {'type': 'apiKey', 'in': 'header', 'name': 'X-Device-Token'}:
                    header = 'X-Device-Token'
                else:
                    raise ValueError(f'Unsupported security scheme: {name}')
                parameters = operation.setdefault('parameters', [])
                if not any(p.get('in') == 'header' and p.get('name') == header for p in parameters):
                    parameters.append({'in': 'header', 'name': header, 'required': False,
                                       'schema': {'type': 'string'}})
    return schema


if __name__ == '__main__':
    source, output = map(Path, sys.argv[1:])
    content = yaml.safe_dump(prepare(yaml.safe_load(source.read_text())), sort_keys=False)
    if not output.exists() or output.read_text() != content:
        output.write_text(content)
