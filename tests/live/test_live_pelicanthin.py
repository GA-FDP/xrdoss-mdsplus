"""Live parity: pelicanthin://d3d must return what the fdp:// relay returns.

    BEARER_TOKEN=... python tests/live/test_live_pelicanthin.py

Needs an environment with mdsip-pelican (the helper), mdsip-fdp, and the fdp
CLI with the d3d device (fdp-core). Fails, rather than skips, without a token.
"""

import os
import sys
import time

import numpy as np

RELAY = "fdp://fdp-d3d-origin.nationalresearchplatform.org:8443/mdsip"
THIN = "pelicanthin://d3d"
TREE, SHOT = "efit01", 198873
EXPRS = [r"\ipmhd", r"dim_of(\ipmhd)", r"\betan", r"\q95"]


def read(url):
    from MDSplus import Connection
    t = time.time()
    conn = Connection(url)
    conn.openTree(TREE, SHOT)
    out = [np.asarray(conn.get(e).data()) for e in EXPRS]
    return out, time.time() - t


def main():
    if not os.environ.get("BEARER_TOKEN"):
        sys.exit("BEARER_TOKEN is unset: the live fetch cannot authenticate")
    relay, t_relay = read(RELAY)
    thin, t_thin = read(THIN)
    for e, a, b in zip(EXPRS, relay, thin):
        assert a.size > 0, "%s came back empty over fdp://" % e
        assert a.shape == b.shape and a.dtype == b.dtype and np.array_equal(a, b), \
            "%s differs: fdp:// %s %s, pelicanthin:// %s %s" % (e, a.dtype, a.shape, b.dtype, b.shape)
        print("  %-16s %s identical" % (e, a.shape))
    print("  %s/%d: fdp:// %.2f s, pelicanthin:// %.2f s" % (TREE, SHOT, t_relay, t_thin))


if __name__ == "__main__":
    main()
