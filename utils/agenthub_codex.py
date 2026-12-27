#!/usr/bin/env python3
"""Apply an immutable, typed Athena run profile before exec of native Codex."""
import json
import os
import sys

from agenthub_profiles import overrides

SUBAGENT_RESTRICTIONS = ['--disable', 'multi_agent', '--disable', 'multi_agent_v2']


def main():
    try:
        binary = os.environ['ATHENA_AGENT_CODEX']
        args = sys.argv[1:]
        if args == ['--version']:
            os.execvpe(binary, [binary, *args], os.environ)
        if not args or args[0] != 'exec' or args[-1] != '-':
            raise ValueError()
        extra = overrides(json.loads(os.environ['ATHENA_AGENT_RUN_PROFILE']))
        os.execvpe(binary, [binary, *args[:-1], *extra, *SUBAGENT_RESTRICTIONS, '-'], os.environ)
    except (KeyError, ValueError, TypeError, OSError):
        print('Cannot apply agent run profile', file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
