"""Creates three tiny real MDSplus trees under <root>/ns/shots/.

    ptop  SIG    a signal; shot 42: [1.5, 2.5, 3.5], shot 44: [10, 20, 30]
          PSUB   subtree
    psub  VAL    shot 42: 7, shot 44: 9
    pbig  HEAD   shot 42 only: 1, written first, so it lies in the datafile's first 1 MiB
          BIG    big_values(): 300000 float32, so the datafile ends a little past 1 MiB
          TAIL   2, written last, so it lies in the short block after 1 MiB

Run in its own process: it sets <tree>_path, which the reader must not inherit.
"""
import os
import sys

import numpy as np

BIG_N = 300000


def big_values():
    return (np.sin(np.arange(BIG_N, dtype=np.float64) * 1e-3) * 1000).astype(np.float32)


def main(root):
    import MDSplus

    shots = os.path.join(root, "ns", "shots")
    for tree in ("ptop", "psub", "pbig"):
        os.makedirs(os.path.join(shots, tree), exist_ok=True)
        os.environ[tree + "_path"] = os.path.join(shots, tree)

    for shot, sig, val in ((42, [1.5, 2.5, 3.5], 7), (44, [10.0, 20.0, 30.0], 9)):
        sub = MDSplus.Tree("psub", shot, "NEW")
        sub.addNode("VAL", "NUMERIC")
        sub.write()
        sub.close()
        top = MDSplus.Tree("ptop", shot, "NEW")
        top.addNode("SIG", "SIGNAL")
        top.addNode("PSUB", "SUBTREE")
        top.write()
        top.close()
        sub = MDSplus.Tree("psub", shot)
        sub.getNode("VAL").putData(MDSplus.Int32(val))
        sub.close()
        top = MDSplus.Tree("ptop", shot)
        top.getNode("SIG").putData(MDSplus.Signal(MDSplus.Float32Array(sig), None,
                                                  MDSplus.Float32Array([0.0, 1.0, 2.0])))
        top.close()

    big = MDSplus.Tree("pbig", 42, "NEW")
    for name in ("HEAD", "BIG", "TAIL"):
        big.addNode(name, "NUMERIC")
    big.getNode("BIG").compress_on_put = False   # on by default; would shrink it below 1 MiB
    big.write()
    big.close()
    big = MDSplus.Tree("pbig", 42)
    big.getNode("HEAD").putData(MDSplus.Int32(1))
    big.getNode("BIG").putData(MDSplus.Float32Array(big_values()))
    big.getNode("TAIL").putData(MDSplus.Int32(2))
    big.close()


if __name__ == "__main__":
    main(sys.argv[1])
