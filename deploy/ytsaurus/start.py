"""Run the small authenticated dev cluster without replacing persisted data."""

import hashlib
import os
import signal
import time
from pathlib import Path

from yt.environment import YTInstance
from yt.environment.api import LocalYtConfig
import yt.yson as yson


class NativeBootstrapYtInstance(YTInstance):
    """Initialize the local cluster through its native administrative client."""

    def create_client(self):
        # The pinned HTTP factory assumes the standard admin user, which is
        # disabled here. Internal initialization already supports the native
        # client used by bootstrap_operator. External HTTP authentication stays on.
        return self.create_native_client()


def main():
    token = os.environ['ATHENA_YT_ADMIN_TOKEN']
    if len(token) < 24:
        raise ValueError('ATHENA_YT_ADMIN_TOKEN must contain at least 24 characters')
    directory = Path('/var/lib/yt/athena')
    config = LocalYtConfig(
        path=str(directory), cluster_name='athena', fqdn='localhost',
        master_count=1, node_count=1, http_proxy_count=1, http_proxy_ports=[80],
        scheduler_count=0, controller_agent_count=0, rpc_proxy_count=0,
        queue_agent_count=0, native_client_supported=True, enable_auth=True,
        create_admin_user=False, initialize_world=True,
        wait_tablet_cell_initialization=True, optimize_config=True,
        jobs_resource_limits={'cpu': 1, 'memory': 0, 'user_slots': 0},
        node_memory_limit_addition=1200 * 1024 * 1024,
        allow_chunk_storage_in_tmpfs=False,
        local_cypress_dir='/var/lib/yt/local-cypress',
        enable_debug_logging=False,
    )
    environment = NativeBootstrapYtInstance(
        str(directory), config, preserve_working_dir=True,
        ytserver_all_path='/usr/bin/ytserver-all',
    )
    # yt_local retains generated configurations on restart. Update only auth,
    # including when the volume was initially bootstrapped without it.
    for filename in environment.config_paths['http_proxy']:
        path = Path(filename)
        with path.open('rb') as stream:
            proxy = yson.load(stream)
        proxy['auth'] = {
            'enable_authentication': True,
            'cypress_token_authenticator': {},
        }
        with path.open('wb') as stream:
            yson.dump(proxy, stream)

    def bootstrap_operator():
        client = environment.create_native_client()
        name = 'athena-operator'
        client.create('user', attributes={'name': name}, ignore_existing=True)
        if name not in client.get('//sys/groups/superusers/@members'):
            client.add_member(name, 'superusers')
        path = '//sys/cypress_tokens/' + hashlib.sha256(token.encode()).hexdigest()
        client.create('map_node', path, attributes={'user': name}, ignore_existing=True)
        if client.get(path + '/@user') != name:
            raise ValueError('operator token is already owned by a different user')

    running = True

    def stop(_signum, _frame):
        nonlocal running
        running = False

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        environment.start(on_masters_started_func=bootstrap_operator)
        print('Athena YTsaurus ready', flush=True)
        while running:
            time.sleep(1)
    finally:
        environment.stop()


if __name__ == '__main__':
    main()
