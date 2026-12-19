"""pelicanthin://<device>: MDSplus thin client over a private mdsip, hermetic.

MDSplus runs mdsip-client-pelicanthin for the scheme; the helper runs
`fdp -D <device> run mdsip -P local`. A stand-in fdp records its arguments and
runs the command in an environment pointing at the fake federation, so the read
goes Connection -> pipe -> mdsip -> libMdsIpPELICAN -> fake federation.

Needs a build (pixi run build) so build/libMdsIpPELICAN.so exists, and mdsip on
the environment's PATH.
"""
import os
import pathlib
import shutil
import subprocess
import sys

import pytest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "pelican"))
from fixture import Federation  # noqa: E402

HELPER = HERE.parent / "scripts" / "mdsip-client-pelicanthin"
PLUGIN_DIR = pathlib.Path(os.environ.get("PELICAN_PLUGIN_DIR", HERE.parent / "build"))
ENV_BIN = pathlib.Path(sys.executable).parent
SEARCH = "/ns/codes/~t|/ns/shots/~t"

pytestmark = pytest.mark.skipif(
    not (PLUGIN_DIR / "libMdsIpPELICAN.so").exists() or not (ENV_BIN / "mdsip").exists(),
    reason="build libMdsIpPELICAN.so first (pixi run build), and mdsip must be installed")

FAKE_FDP = """#!/bin/sh
printf '%s\\n' "$*" > "{args}"
[ "$1" = -D ] && shift 2
[ "$1" = run ] && shift
exec "$@"
"""

CLIENT = """
import json, sys
from MDSplus import Connection
c = Connection(sys.argv[1])
c.openTree("ptop", 42)
print(json.dumps([c.get("sig").data().tolist(), c.get("dim_of(sig)").data().tolist()]))
"""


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


def bin_with_helper(tmp_path, with_fdp=True):
    b = tmp_path / "bin"
    b.mkdir()
    shutil.copy2(HELPER, b / HELPER.name)
    os.symlink(ENV_BIN / "mdsip", b / "mdsip")
    if with_fdp:
        fdp = b / "fdp"
        fdp.write_text(FAKE_FDP.format(args=tmp_path / "fdp-args"))
        fdp.chmod(0o755)
    return b


def env_for(fed, tmp_path, path):
    home = tmp_path / "home"
    (home / ".fdp").mkdir(parents=True)
    (home / ".fdp" / "token").write_text("t1\n")
    env = {k: v for k, v in os.environ.items() if k != "BEARER_TOKEN"}
    env.update(
        HOME=str(home),
        PATH=os.pathsep.join([str(path), str(ENV_BIN), "/usr/bin", "/bin"]),
        FDP_PELICAN_SCHEME="http",
        LD_LIBRARY_PATH=str(PLUGIN_DIR) + os.pathsep + env.get("LD_LIBRARY_PATH", ""),
        default_tree_path="pelican://%s::%s" % (fed.host, SEARCH),
        # The real `fdp run` sets this; the private mdsip needs TreeOpen.fun.
        MDS_PATH=str(ENV_BIN.parent / "tdi"),
    )
    return env


def test_reads_through_the_helper_with_the_device_from_the_url(fed, tmp_path):
    b = bin_with_helper(tmp_path)
    p = subprocess.run([sys.executable, "-c", CLIENT, "pelicanthin://testdev"],
                       env=env_for(fed, tmp_path, b), capture_output=True, text=True,
                       timeout=120)
    assert p.returncode == 0, p.stderr
    assert p.stdout.strip().splitlines()[-1] == "[[1.5, 2.5, 3.5], [0.0, 1.0, 2.0]]"
    assert (tmp_path / "fdp-args").read_text().strip() == "-D testdev run %s -P local" % (b / "mdsip")


def helper(args, path):
    env = dict(os.environ, PATH=os.pathsep.join([str(path), "/usr/bin", "/bin"]))
    return subprocess.run([str(path / HELPER.name)] + args, env=env,
                          capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL)


@pytest.mark.parametrize("host", ["", "-D", "d3d;rm", "a b"])
def test_rejects_a_host_that_is_not_a_device_name(tmp_path, host):
    p = helper([host, "mdsip-server-pelicanthin"], bin_with_helper(tmp_path))
    assert p.returncode == 2
    assert p.stdout == ""
    assert not (tmp_path / "fdp-args").exists()


def test_drops_a_port_from_the_host(tmp_path):
    b = bin_with_helper(tmp_path)
    (b / "fdp").write_text("#!/bin/sh\nprintf '%s\\n' \"$*\" > \"{}\"\n".format(tmp_path / "fdp-args"))
    helper(["cmod:8000", "mdsip-server-pelicanthin"], b)
    assert (tmp_path / "fdp-args").read_text().startswith("-D cmod run ")


def test_without_fdp_it_says_so_on_stderr(tmp_path):
    p = helper(["d3d", "mdsip-server-pelicanthin"], bin_with_helper(tmp_path, with_fdp=False))
    assert p.returncode == 127
    assert p.stdout == ""
    assert "fdp is not installed next to" in p.stderr


def test_runs_the_mdsip_beside_it_not_the_first_on_path(fed, tmp_path):
    # A caller inside another environment has that environment's mdsip first.
    other = tmp_path / "other"
    other.mkdir()
    (other / "mdsip").write_text("#!/bin/sh\ntouch \"{}\"\nexit 1\n".format(tmp_path / "wrong-mdsip"))
    (other / "mdsip").chmod(0o755)
    b = bin_with_helper(tmp_path)
    env = env_for(fed, tmp_path, b)
    env["PATH"] = os.pathsep.join([str(other), str(b), "/usr/bin", "/bin"])
    p = subprocess.run([sys.executable, "-c", CLIENT, "pelicanthin://testdev"],
                       env=env, capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stderr
    assert not (tmp_path / "wrong-mdsip").exists()


def test_ignores_an_fdp_on_path_that_is_not_its_own(tmp_path):
    # Graphviz ships an unrelated `fdp`; only the one beside the helper counts.
    other = tmp_path / "other"
    other.mkdir()
    (other / "fdp").write_text("#!/bin/sh\ntouch \"{}\"\n".format(tmp_path / "wrong-fdp"))
    (other / "fdp").chmod(0o755)
    b = bin_with_helper(tmp_path, with_fdp=False)
    env = dict(os.environ, PATH=os.pathsep.join([str(b), str(other), "/usr/bin", "/bin"]))
    p = subprocess.run([str(b / HELPER.name), "d3d", "x"], env=env, capture_output=True,
                       text=True, timeout=30, stdin=subprocess.DEVNULL)
    assert p.returncode == 127
    assert not (tmp_path / "wrong-fdp").exists()
