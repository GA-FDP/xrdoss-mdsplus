"""libMdsIpPELICAN.so end to end: stock MDSplus reads trees over pelican://...::

Needs a build (pixi run build) so build/libMdsIpPELICAN.so exists.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import threading
import time

import pytest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "pelican"))
from fixture import Federation  # noqa: E402
from make_trees import BIG_N, big_values  # noqa: E402

PLUGIN_DIR = pathlib.Path(os.environ.get("PELICAN_PLUGIN_DIR", HERE.parent / "build"))
SEARCH = "/ns/codes/~t|/ns/shots/~t"

pytestmark = pytest.mark.skipif(
    not (PLUGIN_DIR / "libMdsIpPELICAN.so").exists(),
    reason="build libMdsIpPELICAN.so first (pixi run build)")


@pytest.fixture(scope="module")
def trees(tmp_path_factory):
    root = tmp_path_factory.mktemp("pelican")
    subprocess.run([sys.executable, str(HERE / "pelican" / "make_trees.py"), str(root)],
                   check=True)
    return root


@pytest.fixture
def fed(trees):
    f = Federation(str(trees), token="t1")
    yield f
    f.close()


def run(fed, steps, tmp_path, token="t1", search=SEARCH):
    home = tmp_path / "home"
    (home / ".fdp").mkdir(parents=True, exist_ok=True)
    (home / ".fdp" / "token").write_text(token + "\n")
    env = {k: v for k, v in os.environ.items() if k != "BEARER_TOKEN"}
    env.update(
        HOME=str(home),
        FDP_PELICAN_SCHEME="http",
        LD_LIBRARY_PATH=str(PLUGIN_DIR) + os.pathsep + env.get("LD_LIBRARY_PATH", ""),
        default_tree_path="pelican://%s::%s" % (fed.host, search),
    )
    p = subprocess.run([sys.executable, str(HERE / "pelican" / "reader.py"),
                        json.dumps(steps), str(tmp_path)],
                       env=env, capture_output=True, text=True, timeout=120)
    detail = "stdout:\n%s\nstderr:\n%s" % (p.stdout, p.stderr)
    assert p.returncode == 0, detail
    try:
        return json.loads(p.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError) as e:
        raise AssertionError("unparseable reader output (%r)\n%s" % (e, detail))


def at_sync(tmp_path, name, action):
    """On a daemon thread: when the reader reaches {"sync": name}, run action(), then release it."""
    def wait():
        ready = tmp_path / (name + ".ready")
        deadline = time.time() + 30
        while not ready.exists():
            if time.time() > deadline:
                raise AssertionError("reader never reached sync point %r" % name)
            time.sleep(0.05)
        action()
        (tmp_path / (name + ".go")).touch()
    t = threading.Thread(target=wait, daemon=True)
    t.start()
    return t


def rotate_token(fed, tmp_path, new, name="rotate"):
    """At sync point `name`, the cache starts demanding `new` and ~/.fdp/token holds it."""
    def rotate():
        fed.token = new
        (tmp_path / "home" / ".fdp" / "token").write_text(new + "\n")
    return at_sync(tmp_path, name, rotate)


def test_reads_a_signal_and_its_time_base(fed, tmp_path):
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"read": ["ptop", 42, "dim_of(sig)"]}], tmp_path)
    assert r == [{"ok": [1.5, 2.5, 3.5]}, {"ok": [0.0, 1.0, 2.0]}]


def test_reads_through_a_subtree(fed, tmp_path):
    assert run(fed, [{"read": ["ptop", 42, r"\PSUB::TOP:VAL"]}], tmp_path) == [{"ok": 7}]


def test_missing_shot_is_a_tree_open_error(fed, tmp_path):
    r = run(fed, [{"read": ["ptop", 43, "sig"]}], tmp_path)
    assert "FOPEN" in r[0]["error"]


def test_learned_order_tries_the_winning_alternative_first(fed, tmp_path):
    run(fed, [{"read": ["ptop", 42, "sig"]},
              {"read": ["ptop", 42, r"\PSUB::TOP:VAL"]}], tmp_path)
    codes = {k: v for k, v in fed.requests.items() if k.startswith("/ns/codes/")}
    # Only the very first open walks past codes/; everything after goes to shots/ first.
    assert codes == {"/ns/codes/ptop/ptop_042.tree": 1}


def test_known_missing_objects_are_not_asked_for_twice(fed, tmp_path):
    run(fed, [{"read": ["ptop", 43, "sig"]}, {"read": ["ptop", 43, "sig"]}], tmp_path)
    assert fed.requests["/ns/codes/ptop/ptop_043.tree"] == 1
    assert fed.requests["/ns/shots/ptop/ptop_043.tree"] == 1


def test_open_for_edit_is_refused(fed, tmp_path):
    r = run(fed, [{"edit": ["ptop", 42]}], tmp_path)
    assert "FOPENW" in r[0]["error"]
    assert not [k for k in fed.requests if "ptop_042" in k]   # refused before any fetch


def test_closing_every_tree_drops_the_session_and_reopening_starts_cold(fed, tmp_path):
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"close_all": None},
                  {"read": ["ptop", 42, "sig"]},
                  {"read": ["psub", 42, "val"]}], tmp_path)
    assert r == [{"ok": [1.5, 2.5, 3.5]}, {"ok": "closed"}, {"ok": [1.5, 2.5, 3.5]}, {"ok": 7}]
    # Intended: learned order and caches are per-connection state and do not survive a reconnect.
    assert fed.requests["/ns/codes/ptop/ptop_042.tree"] == 2


def test_a_reconnect_reuses_the_connection_and_the_cache_choice(fed, tmp_path):
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"close_all": None},
                  {"read": ["ptop", 44, "sig"]}], tmp_path)
    assert r == [{"ok": [1.5, 2.5, 3.5]}, {"ok": "closed"}, {"ok": [10.0, 20.0, 30.0]}]
    # One tree per shot is the common pipeline shape: no discovery and no new
    # connection per tree.
    assert fed.discovery == {"well-known": 1, "director": 1}
    assert len({addr[1] for _, addr in fed.peers}) == 1


def test_a_reused_cache_choice_does_not_hide_another_namespace(fed, tmp_path):
    # ptop shot 77 exists only under /ns2, which the first namespace's cache does not serve.
    src, dst = pathlib.Path(fed.root) / "ns" / "shots" / "ptop", pathlib.Path(fed.root) / "ns2" / "shots" / "ptop"
    dst.mkdir(parents=True, exist_ok=True)
    for ext in ("tree", "characteristics", "datafile"):
        shutil.copyfile(src / ("ptop_044." + ext), dst / ("ptop_077." + ext))
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"close_all": None},
                  {"read": ["ptop", 77, "sig"]}], tmp_path,
            search="/ns/codes/~t|/ns/shots/~t|/ns2/shots/~t")
    assert r == [{"ok": [1.5, 2.5, 3.5]}, {"ok": "closed"}, {"ok": [10.0, 20.0, 30.0]}]
    # One director question per namespace, and no wasted request at the wrong cache.
    assert fed.discovery == {"well-known": 1, "director": 2}
    assert fed.requests["/ns2/shots/ptop/ptop_077.tree"] == 1


def test_a_forked_child_does_not_take_the_connection_its_parent_parked(fed, tmp_path):
    marks = {}
    at_sync(tmp_path, "prefork", lambda: marks.__setitem__("pre", len(fed.peers)))
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"close_all": None},          # parks the parent's connection
                  {"sync": "prefork"},
                  {"fork_read": ["ptop", 44, "sig"]},
                  {"read": ["ptop", 44, "dim_of(sig)"]}], tmp_path)
    assert r[3] == {"ok": [10.0, 20.0, 30.0]}
    assert r[4] == {"ok": [0.0, 1.0, 2.0]}
    parent_ports = {addr[1] for _, addr in fed.peers[:marks["pre"]]}
    child = [addr[1] for obj, addr in fed.peers[marks["pre"]:]
             if obj.startswith("/ns/shots/ptop/ptop_044.tree")]
    assert parent_ports and child
    assert child[0] not in parent_ports


def test_token_is_reread_after_a_401(fed, tmp_path):
    t = rotate_token(fed, tmp_path, "t2")
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"sync": "rotate"},
                  {"read": ["ptop", 44, "sig"]}], tmp_path, token="t1")
    t.join()
    assert r[2] == {"ok": [10.0, 20.0, 30.0]}
    assert fed.unauthorized == 1


def test_a_file_just_over_one_block_reads_across_the_boundary_and_its_tail(fed, trees, tmp_path):
    datafile = "/ns/shots/pbig/pbig_042.datafile"
    size = (trees / datafile.lstrip("/")).stat().st_size
    assert 1 << 20 < size < 2 << 20           # a full first block, then a short tail block
    head_block = (datafile, "bytes=0-1048575")
    tail_block = (datafile, "bytes=1048576-%d" % (size - 1))   # clipped to the size block 0 reported
    t = rotate_token(fed, tmp_path, "t2")
    r = run(fed, [{"read": ["pbig", 42, "HEAD"]},       # opens the datafile: first block only
                  {"sync": "rotate"},
                  {"read": ["pbig", 42, "BIG"]},        # spans both blocks; tail fetch gets a 401
                  {"read": ["pbig", 42, "TAIL"]}],      # wholly inside the tail block
            tmp_path, token="t1")
    t.join()
    assert r[0] == {"ok": 1}
    assert r[2]["ok"] == big_values().tolist()
    assert len(r[2]["ok"]) == BIG_N
    assert r[3] == {"ok": 2}
    assert fed.ranges[head_block] == 1        # cached; never refetched after the rotation
    assert fed.ranges[tail_block] == 2        # 401 with the old token, then 206 with the new one
    assert fed.unauthorized == 1


def test_a_forked_child_reads_after_the_parent_opened_a_tree(fed, tmp_path):
    marks = {}
    at_sync(tmp_path, "prefork", lambda: marks.__setitem__("pre", len(fed.peers)))
    at_sync(tmp_path, "postfork", lambda: marks.__setitem__("post", len(fed.peers)))
    r = run(fed, [{"read": ["ptop", 42, "sig"]},
                  {"sync": "prefork"},
                  {"fork_read": ["ptop", 44, "sig"]},
                  {"sync": "postfork"},
                  {"read": ["ptop", 44, "dim_of(sig)"]}], tmp_path)   # parent, after the child exited
    assert r[0] == {"ok": [1.5, 2.5, 3.5]}
    assert r[2] == {"ok": [10.0, 20.0, 30.0]}
    assert r[4] == {"ok": [0.0, 1.0, 2.0]}
    parent_ports = {addr[1] for _, addr in fed.peers[:marks["pre"]]}
    child = [(obj, addr) for obj, addr in fed.peers[marks["pre"]:marks["post"]]
             if obj.startswith("/ns/shots/ptop/ptop_044.")]
    assert parent_ports and child
    # The child opened its own connection instead of writing on the parent's inherited socket.
    assert not {addr[1] for _, addr in child} & parent_ports
