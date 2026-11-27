"""What people do with supports in Lychee, from `rs_cli lysdump` and `rs_cli lyseval` output.

    python tools/lychee_fit.py <prefix of lysdump> [<lyseval.csv>]

Prints, for wheels and for the rest: at which face angles people put tips, how densely, with what tip sizes, and
how close our points come to theirs.
"""
import sys

import numpy as np
import pandas as pd


def category(path: str) -> str:
    return "wheels" if "\\Wheels\\" in path or "\\WS Wheels\\" in path else "other"


def main() -> None:
    prefix = sys.argv[1]
    models = pd.read_csv(prefix + "_models.csv")
    tips = pd.read_csv(prefix + "_tips.csv")
    models["cat"] = models["file"].map(category)
    tips["cat"] = tips["file"].map(category)
    bins = list(range(0, 180, 5))
    for cat, m in models.groupby("cat"):
        t = tips[tips["cat"] == cat]
        print(f"\n=== {cat}: {m['file'].nunique()} projects, {len(m)} models, {len(t)} tips "
              f"({len(t) / len(m):.0f} per model), braces {m['braces'].sum() / max(1, m['tips'].sum()):.2f} per tip")
        print("tip angle from straight down, percentiles 50/80/90/95/99:",
              np.percentile(t["angle"], [50, 80, 90, 95, 99]).round(0))
        area = np.array([m[f"area{b}"].sum() for b in bins])
        count = np.array([m[f"tips{b}"].sum() for b in bins])
        print(" angle  area mm2  tips  tips/mm2  share of tips  median nearest mm")
        for i, b in enumerate(bins[:20]):
            near = t.loc[t["angle"] == b, "nearest"]
            near = near[near < 50]
            print(f" {b:5d} {area[i]:9.0f} {count[i]:5d} {count[i] / max(area[i], 1e-9):9.3f} "
                  f"{count[i] / count.sum():13.3f} {near.median() if len(near) else float('nan'):10.2f}")
        print("sizes, median: contactD %.2f  tipD %.2f  tipLength %.2f;  on model %.2f" % (
            t["contactD"].median(), t["tipD"].median(), t["tipLength"].median(), t["onModel"].mean()))
        print("contactD by share:", t["contactD"].round(2).value_counts(normalize=True).head(6).round(2).to_dict())
    if len(sys.argv) > 2:
        ev = pd.read_csv(sys.argv[2]).drop_duplicates(["file", "object", "tris"])
        ev["cat"] = ev["file"].map(category)
        print("\n=== our points against theirs (per model, mean)")
        for cat, e in ev.groupby("cat"):
            w = e["theirs"]  # weighted by their tips, so big models count by their size
            print(f"{cat}: {len(e)} models, ours/theirs {e['ours'].sum() / w.sum():.2f}, "
                  f"recall@1 {np.average(e['recall1'], weights=w):.2f} precision@1 "
                  f"{np.average(e['precision1'], weights=e['ours'].clip(lower=1)):.2f}, "
                  f"recall@2 {np.average(e['recall2'], weights=w):.2f} precision@2 "
                  f"{np.average(e['precision2'], weights=e['ours'].clip(lower=1)):.2f}")


if __name__ == "__main__":
    main()
