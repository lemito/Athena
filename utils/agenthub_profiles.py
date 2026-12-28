"""Typed run profiles and a metadata-only inventory of local Codex configuration."""
import json
import os
from pathlib import Path
import re
import tomllib

DEFAULT_PROFILE = '0' * 32
MODEL = re.compile(r'[A-Za-z0-9][A-Za-z0-9_.:/-]{0,99}')
MCP_NAME = re.compile(r'[A-Za-z0-9_-]{1,100}')
SKILL_NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}')


def settings(value):
    if not isinstance(value, dict):
        raise ValueError('Invalid run profile')
    model, blocked = value.get('model', ''), value.get('disabled_mcp', [])
    if not isinstance(model, str) or (model and not MODEL.fullmatch(model)):
        raise ValueError('Invalid model name')
    if not isinstance(blocked, list) or len(blocked) > 100 or any(not isinstance(name, str) or not MCP_NAME.fullmatch(name) for name in blocked):
        raise ValueError('Invalid MCP identifiers')
    return {'model': model, 'disabled_mcp': sorted(set(blocked))}


def overrides(value):
    """Only these typed restrictions can reach the native CLI; no raw -c input."""
    value = settings(value)
    args = ['--model', value['model']] if value['model'] else []
    for name in value['disabled_mcp']:
        # The pinned CLI's legacy -c parser does not unquote dotted keys.
        # Restrict identifiers instead of interpolating arbitrary TOML keys.
        args.extend(['-c', f'mcp_servers.{name}.enabled=false'])
    return args


def read_metadata(path):
    try:
        with path.open('r', encoding='utf-8') as file:
            text = file.read(8192)
    except (OSError, UnicodeError):
        return None
    if not text.startswith('---\n') or '\n---' not in text[4:]:
        return None
    header = text[4:].split('\n---', 1)[0]
    def field(name):
        match = re.search(r'^' + name + r':[ \t]*([^\n]*)(?:\n((?:[ \t]+[^\n]*\n?)*))?', header, re.MULTILINE)
        if not match:
            return ''
        value = match[1].strip()
        if value in ('>', '|', '>-', '|-'):
            value = ' '.join((match[2] or '').split())
        elif value.startswith('"'):
            try:
                value = json.loads(value)
            except ValueError:
                return ''
        elif len(value) > 1 and value.startswith("'") and value.endswith("'"):
            value = value[1:-1].replace("''", "'")
        return re.sub(r'[\x00-\x1f\x7f]', ' ', value) if isinstance(value, str) else ''
    name, description = field('name'), field('description')
    return {'name': name[:100], 'description': description[:600]} if name and description else None


def inventory(project, roots, environment=None):
    """Return metadata only; omit commands, URLs and credential fields."""
    env = os.environ if environment is None else environment
    home = Path(env.get('HOME') or Path.home())
    codex_home = Path(env.get('CODEX_HOME') or home / '.codex')
    project = Path(project).resolve(strict=True)
    allowed = [Path(root).resolve(strict=True) for root in roots if project.is_relative_to(Path(root).resolve(strict=True))]
    if not allowed:
        raise ValueError('Project outside allowed roots')
    boundary = min(allowed, key=lambda path: len(path.parts))
    ancestors = []
    current = project
    while current.is_relative_to(boundary):
        ancestors.append(current)
        if current == boundary:
            break
        current = current.parent
    layers = [(codex_home / 'config.toml', 'user')]
    layers.extend((path / '.codex/config.toml', 'project') for path in reversed(ancestors))
    servers, rules, warnings, sources = {}, [], [], []
    for path, scope in layers:
        if not path.is_file():
            continue
        try:
            with path.open('rb') as file:
                raw = file.read(262145)
            if len(raw) > 262144:
                raise ValueError()
            data = tomllib.loads(raw.decode('utf-8'))
            sources.append({'path': str(path), 'scope': scope})
            config = data.get('skills', {}).get('config')
            if isinstance(config, list):
                rules = config
            for name, entry in data.get('mcp_servers', {}).items():
                if not isinstance(entry, dict):
                    continue
                if len(name) > 200 or (name not in servers and len(servers) >= 100):
                    continue
                previous = servers.get(name, {})
                servers[name] = {'name': name, 'source': str(path), 'scope': scope,
                                 'transport': 'stdio' if 'command' in entry else 'http' if 'url' in entry else previous.get('transport', 'unknown'),
                                 'configured_enabled': entry.get('enabled', previous.get('configured_enabled', True)) is not False,
                                 'controllable': bool(MCP_NAME.fullmatch(name)), 'connection': 'not_checked'}
        except (OSError, UnicodeError, ValueError, AttributeError, TypeError):
            warnings.append({'source': str(path), 'code': 'config_unreadable'})
    skill_roots = [(home / '.agents/skills', 'user'), (codex_home / 'skills', 'legacy'),
                   (Path('/etc/codex/skills'), 'system')]
    skill_roots.extend((path / '.agents/skills', 'project') for path in reversed(ancestors))
    skills, seen = [], set()
    for root, scope in skill_roots:
        if not root.is_dir():
            continue
        # Bound recursion and do not follow directory symlinks while walking.
        # A symlink directly naming a skill directory is supported explicitly.
        pending = [(root, 0)]
        visited = 0
        while pending and len(skills) < 200 and visited < 1000:
            directory, depth = pending.pop()
            visited += 1
            try:
                path = directory / 'SKILL.md'
                if path.is_file():
                    resolved = str(path.resolve())
                    metadata = read_metadata(path)
                    if metadata and resolved not in seen:
                        enabled = True
                        for rule in rules:
                            if isinstance(rule, dict) and (rule.get('path') == resolved or rule.get('name') == metadata['name']):
                                enabled = rule.get('enabled') is not False
                        skills.append({**metadata, 'path': resolved, 'scope': scope, 'configured_enabled': enabled,
                                       'invocable': bool(SKILL_NAME.fullmatch(metadata['name'])) and enabled})
                        seen.add(resolved)
                    continue
                if depth < 5:
                    for child in sorted(directory.iterdir(), reverse=True):
                        if child.is_dir() and (not child.is_symlink() or (child / 'SKILL.md').is_file()):
                            pending.append((child, depth + 1))
            except OSError:
                continue
    counts = {}
    for skill in skills:
        counts[skill['name']] = counts.get(skill['name'], 0) + 1
    for skill in skills:
        skill['invocable'] = skill['invocable'] and counts[skill['name']] == 1
    instructions = []
    for path, scope in [(codex_home, 'user'), *((path, 'project') for path in reversed(ancestors))]:
        for name in ('AGENTS.override.md', 'AGENTS.md'):
            file = path / name
            if file.is_file():
                instructions.append({'path': str(file), 'scope': scope})
                break
    return {'skills': sorted(skills, key=lambda row: row['name']), 'mcp': sorted(servers.values(), key=lambda row: row['name']),
            'instructions': instructions, 'config_sources': sources, 'warnings': warnings,
            'complete': False, 'note': 'Local files only; plugin inventory and live MCP tools are not queried.'}


def configuration_snapshot(catalog, prompt, profile):
    """Record local metadata at submission, without claiming that Codex loaded it."""
    mentions = set(re.findall(r'(?<![\w$-])\$([A-Za-z0-9][A-Za-z0-9_-]{0,63})(?![\w-])', prompt))
    blocked = set(profile['disabled_mcp'])
    return {
        'adapter': {'provider': 'codex', 'required_version': '0.180.0', 'transport': 'exec-jsonl',
                    'start': True, 'cancel': True, 'resume': False, 'interactive_input': False,
                    'sandbox': 'read-only', 'subagents': False},
        'model_source': 'profile' if profile['model'] else 'codex',
        'config_sources': catalog['config_sources'],
        'instructions': catalog['instructions'],
        'warnings': catalog['warnings'],
        'skills': [{key: skill[key] for key in ('name', 'path', 'scope', 'invocable')}
                   for skill in catalog['skills'] if skill['name'] in mentions],
        'mcp': [{**server, 'blocked_by_profile': server['name'] in blocked} for server in catalog['mcp']],
    }
