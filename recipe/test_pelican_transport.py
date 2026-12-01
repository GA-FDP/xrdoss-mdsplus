"""Package test for mdsip-pelican: does MDSplus find the transport on its own?

LoadIo falls back silently to the tunnel transport for an unknown scheme, so the
test compares addresses instead of trusting that a connection "works". It
re-execs with LD_LIBRARY_PATH scrubbed, because the package's claim is that
none is needed (libMdsShr.so has RPATH $ORIGIN/.).
"""
import ctypes
import os
import sys

SCRUBBED = "_MDSIP_PELICAN_TEST_SCRUBBED"

if not os.environ.get(SCRUBBED):
    env = dict(os.environ)
    for var in ("LD_LIBRARY_PATH", "MDSPLUS_LIBRARY_PATH", "MDSPLUS_DIR"):
        env.pop(var, None)
    env[SCRUBBED] = "1"
    os.execve(sys.executable, [sys.executable, os.path.abspath(__file__)], env)

from MDSplus.version import load_library  # noqa: E402

mdsipshr = load_library("MdsIpShr")
mdsipshr.LoadIo.restype = ctypes.c_void_p
mdsipshr.LoadIo.argtypes = [ctypes.c_char_p]
fallback = mdsipshr.LoadIo(b"no-such-protocol")
tcp = mdsipshr.LoadIo(b"tcp")
pelican = mdsipshr.LoadIo(b"pelican")
assert fallback, "LoadIo returned NULL for an unknown protocol; the test measures nothing"
assert tcp and tcp != fallback, "MDSplus cannot load any transport here"
assert pelican != fallback, "libMdsIpPELICAN.so was not found next to libMdsShr.so"
assert pelican != tcp, "LoadIo('pelican') returned the TCP transport"
print("LoadIo('pelican') resolved with no LD_LIBRARY_PATH")
