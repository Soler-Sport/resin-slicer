"""Scores an auto-support preset against the supports people placed in Lychee projects (rs_cli lyseval).

    python tools/lychee_eval.py <rs_cli.exe> <list.txt> <out dir> <preset id>[,<preset id>...] [<supports.json>]

The projects of the list are split by category (wheels or other, as in lychee_train.py); with two presets the first
supports the wheels and the second the rest. Runs a few rs_cli at a time, then prints, weighted by tips: recall and
precision at 1 mm, F1 of the one-to-one matching within 1 mm (`matched`, the main figure: clusters do not count
twice), how many points we put per one of theirs, and the mean contact diameter error of the matched points.
"""
import os
import subprocess
import sys

import pandas as pd

from lychee_train import category

JOBS = 4   # rs_cli at a time
CHUNK = 6  # projects per rs_cli run


def summary(e: pd.DataFrame) -> str:
    t, o, m = e.theirs.sum(), e.ours.sum(), e.matched1.sum()
    r1 = (e.recall1 * e.theirs).sum() / t
    p1 = (e.precision1 * e.ours).sum() / max(o, 1)
    return (f"models {len(e):4d}  ours/theirs {o / t:4.2f}  @1 r {r1:.3f} p {p1:.3f}  "
            f"matched F1 {2 * m / (t + o):.3f}  size err {(e.sizeErr * e.matched1).sum() / max(m, 1):.3f} mm")


def main() -> None:
    cli, lst, out, presets = sys.argv[1:5]
    catalog = sys.argv[5] if len(sys.argv) > 5 else os.path.join(os.path.dirname(__file__), "..", "data", "supports", "supports.json")
    presets = presets.split(",")
    os.makedirs(out, exist_ok=True)
    files = [l.strip() for l in open(lst, encoding="utf-8") if l.strip()]
    runs = []
    for cat, preset in zip(["wheels", "other"], presets * 2 if len(presets) == 1 else presets):
        mine = [f for f in files if category(f) == cat]
        for k in range(0, len(mine), CHUNK):
            part = os.path.join(out, f"{cat}-{k // CHUNK:03d}")
            with open(part + ".txt", "w", encoding="utf-8") as f:
                f.write("\n".join(mine[k:k + CHUNK]) + "\n")
            if os.path.exists(part + ".csv"):
                os.remove(part + ".csv")
            runs.append(([cli, "lyseval", part + ".txt", part + ".csv", catalog, preset], cat))
    live = []
    for r, _ in runs:
        while len([p for p in live if p.poll() is None]) >= JOBS:
            next(p for p in live if p.poll() is None).wait()
        live.append(subprocess.Popen(r, stderr=subprocess.DEVNULL))
    for p in live:
        p.wait()
    e = pd.concat([pd.read_csv(r[3]).assign(cat=cat) for r, cat in runs if os.path.exists(r[3])])
    e.to_csv(os.path.join(out, "all.csv"), index=False)
    for cat in ["wheels", "other"]:
        if (e.cat == cat).any():
            print(f"{cat:7s}", summary(e[e.cat == cat]))
    print("all    ", summary(e))


if __name__ == "__main__":
    main()
