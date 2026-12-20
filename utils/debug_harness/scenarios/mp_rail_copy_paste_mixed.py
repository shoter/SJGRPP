"""
Copy and paste of railways between builds with and without the feature (OTTD_OLD_EXE: a build of the commit the
feature starts from, made with the same version so that it may join). A paste only sends the existing build commands,
so a client with the feature pastes on a server without it, and a client without it plays along on a server with it:
1. server without the feature, client 1 with it (pastes), client 2 without it;
2. server with the feature, client 1 with it (pastes), client 2 without it.
Both runs check what mp_rail_copy_paste.py checks: every piece built, nobody dropped, no desync, and the server and
client 2 see the pasted area exactly like the source.
"""

import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from mp import Cluster  # noqa: E402
from mp_rail_copy_paste import SERVER_CONFIG, paste_in_cluster  # noqa: E402
from rail_copy_paste import CONFIG  # noqa: E402


def mixed_cluster(ctx, session: str, old_exe: Path, old_server: bool) -> Cluster:
    cluster = Cluster(clients=2, session=session, root=ctx.out / "instances", seed=4242, company="new",
                      server_config=SERVER_CONFIG, client_config=CONFIG)
    if old_server:
        cluster.server.exe = old_exe
    cluster.clients[1].exe = old_exe
    ctx.clusters.append(cluster)
    ctx.instances += cluster.instances
    cluster.start()
    return cluster


def run(ctx):
    old = os.environ.get("OTTD_OLD_EXE")
    if not old:
        ctx.note("OTTD_OLD_EXE not set: nothing to run")
        return
    old_exe = Path(old)

    cluster = mixed_cluster(ctx, "old_server", old_exe, old_server=True)
    paste_in_cluster(ctx, cluster, "old server: ", "old_server_", with_watch=(False, True, False))
    cluster.stop()
    # Stopped on purpose: not a health problem of the scenario.
    ctx.clusters.remove(cluster)
    ctx.instances = [i for i in ctx.instances if i not in cluster.instances]

    cluster = mixed_cluster(ctx, "new_server", old_exe, old_server=False)
    paste_in_cluster(ctx, cluster, "new server, old client 2: ", "new_server_", with_watch=(True, True, False))
