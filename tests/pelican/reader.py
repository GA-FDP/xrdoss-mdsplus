"""Runs MDSplus steps in a fresh process and prints one JSON list of results.

A fresh process because MDSplus reads default_tree_path once and caches its
connections. Every tree a step opens stays open until the process exits: treeshr
drops the pelican:// connection (and with it the plugin's session -- learned
alternative order, block and negative caches, token) when its last tree closes,
so holding them lets later steps exercise one live session. Steps (argv[1], JSON): {"read": [tree, shot, expr]},
{"edit": [tree, shot]}, {"close_all": null} (drop every held tree, so treeshr
closes the connection), {"sync": name} (touch <syncdir>/<name>.ready, wait
for <name>.go), {"fork_read": [tree, shot, expr]} (read in a forked child).
"""
import gc
import json
import os
import sys
import time

import MDSplus
import numpy as np

steps = json.loads(sys.argv[1])
syncdir = sys.argv[2]


held = []


def value(tree, shot, expr):
    t = MDSplus.Tree(tree, shot, "readonly")
    held.append(t)
    return np.asarray(t.tdiExecute(expr).data()).tolist()


def fork_read(args):
    r, w = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(r)
        try:
            res = {"ok": value(*args)}
        except Exception as e:
            res = {"error": repr(e)}
        os.write(w, json.dumps(res).encode())
        os._exit(0)
    os.close(w)
    data = b""
    while True:
        chunk = os.read(r, 65536)
        if not chunk:
            break
        data += chunk
    os.waitpid(pid, 0)
    return json.loads(data)


out = []
for step in steps:
    kind, args = next(iter(step.items()))
    try:
        if kind == "read":
            out.append({"ok": value(*args)})
        elif kind == "edit":
            held.append(MDSplus.Tree(args[0], args[1], "EDIT"))
            out.append({"ok": "opened for edit"})
        elif kind == "close_all":
            del held[:]
            gc.collect()
            out.append({"ok": "closed"})
        elif kind == "sync":
            open(os.path.join(syncdir, args + ".ready"), "w").close()
            deadline = time.time() + 30
            while not os.path.exists(os.path.join(syncdir, args + ".go")):
                if time.time() > deadline:
                    raise TimeoutError(args)
                time.sleep(0.05)
            out.append({"ok": "synced"})
        elif kind == "fork_read":
            out.append(fork_read(args))
    except Exception as e:
        out.append({"error": repr(e)})
print(json.dumps(out))
