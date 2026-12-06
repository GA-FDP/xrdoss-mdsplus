"""Live fetch through the production origin with an installed mdsip-fdp.

    BEARER_TOKEN=... python tests/live/test_live_fetch.py [URL]

CI's live job runs this against the just-built package. It is kept out of
recipe/ so no recipe test ever needs a credential: rattler-build renders a test's
env entries into the package. Fails, rather than skips, without a token; the
workflow decides when skipping is acceptable (fork PRs).
"""

import os
import sys

DEFAULT_URL = "fdp://fdp-d3d-origin.nationalresearchplatform.org:8443/mdsip"
TREE, SHOT, SIGNAL = "efit01", 198873, r"\ipmhd"


def main():
    if not os.environ.get("BEARER_TOKEN"):
        sys.exit("BEARER_TOKEN is unset: the live fetch cannot authenticate")
    url = sys.argv[1] if len(sys.argv) > 1 else (os.environ.get("FDP_TEST_URL") or DEFAULT_URL)

    import MDSplus
    from MDSplus import Connection

    print("live fetch:")
    print("  MDSplus from %s" % os.path.dirname(MDSplus.__file__))
    print("  %s" % url)
    conn = Connection(url)
    conn.openTree(TREE, SHOT)
    data = conn.get(SIGNAL).data()
    assert data.size > 0, "%s came back empty" % SIGNAL
    print("  %s %s/%d -> %s" % (SIGNAL, TREE, SHOT, data.shape))


if __name__ == "__main__":
    main()
