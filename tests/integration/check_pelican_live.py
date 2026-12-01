"""Manual check: pelican:// thick client against production, compared with fdp://.

    BEARER_TOKEN=$(fdp env | sed -n "s/^export BEARER_TOKEN=//p" | tr -d "'") \
    LD_LIBRARY_PATH=build pixi run python tests/integration/check_pelican_live.py

Exits 1 on any value mismatch, or if opening the d3d top tree cold takes 10 s
or more (the spec's target). Runs each half in its own process, because MDSplus
reads default_tree_path once.
"""
import json
import subprocess
import sys

FED = "osg-htc.org:443"
NS = "/fdp-d3d/archives/mdsplus"
SEARCH = "|".join(NS + p for p in ("/codes/~t/~j~i/~h~g/~f~e/~d~c", "/usershots/~t",
                                   "/models/~t", "/shots/~t/~f~e/~d~c"))
FDP = "fdp://fdp-d3d-origin.nationalresearchplatform.org:8443/mdsip"
CASES = [["efit01", 190000, r"\ipmhd"], ["efit01", 204019, r"\q95"],
         ["bolom", 190000, r"\prad_tot"]]

THICK = r'''
import json, os, sys, time
os.environ["default_tree_path"] = "pelican://%s::%s"
import MDSplus, numpy as np
out = {}
t0 = time.time(); MDSplus.Tree("d3d", 190000, "readonly"); out["d3d_open_s"] = time.time() - t0
out["values"] = [np.asarray(MDSplus.Tree(t, s, "readonly").tdiExecute(e).data()).tolist()
                 for t, s, e in json.loads(sys.argv[1])]
print(json.dumps(out))
''' % (FED, SEARCH)

REMOTE = r'''
import json, sys
import MDSplus, numpy as np
c = MDSplus.Connection("%s")
vals = []
for t, s, e in json.loads(sys.argv[1]):
    c.openTree(t, s); vals.append(np.asarray(c.get(e).data()).tolist())
print(json.dumps({"values": vals}))
''' % FDP


def run(code):
    p = subprocess.run([sys.executable, "-c", code, json.dumps(CASES)],
                       capture_output=True, text=True, timeout=600)
    if p.returncode:
        sys.exit("failed:\n" + p.stderr)
    return json.loads(p.stdout.strip().splitlines()[-1])


thick, remote = run(THICK), run(REMOTE)
ok = True
for case, a, b in zip(CASES, thick["values"], remote["values"]):
    same = a == b
    ok &= same
    print("%-7s %6d %-10s %s" % (case[0], case[1], case[2], "match" if same else "MISMATCH"))
print("d3d top tree, cold open: %.1f s (target < 10 s)" % thick["d3d_open_s"])
ok &= thick["d3d_open_s"] < 10
sys.exit(0 if ok else 1)
