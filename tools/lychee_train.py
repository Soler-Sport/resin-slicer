"""Trains the learned support placement on `rs_cli lyscand` output and writes it into the program.

    python tools/lychee_train.py <train prefix>[,<train prefix>...] <test prefix> <out .inc>

One model for wheels and one for the rest: gradient-boosted trees saying how likely people put a tip at a candidate
point. They are written as C++ arrays (core/src/learned_supports_model.inc), read by learnedSupportPoints.
"""
import re
import sys

import numpy as np
import pandas as pd
from sklearn.ensemble import HistGradientBoostingClassifier
from sklearn.metrics import average_precision_score, roc_auc_score

KEEP_NEGATIVE = 10  # rs_cli lyscand keeps one negative in this many
FEATURES = [f"f{i}" for i in range(14)]
CATEGORIES = ["wheels", "other"]


def category(path: str) -> str:
    m = re.search(r"\\lys_sample\\(\d{3})_", path)  # the local test copies: the first 30 are wheels
    if m:
        return "wheels" if int(m.group(1)) <= 30 else "other"
    return "wheels" if "\\Wheels\\" in path or "\\WS Wheels\\" in path else "other"


def load(prefix: str) -> pd.DataFrame:
    models = pd.read_csv(prefix + "_cmodels.csv")
    models["cat"] = models["file"].map(category)
    # copies of one model stored as separate meshes in a project: once is enough
    models = models.drop_duplicates(["file", "tris", "tips", "candidates"])
    cand = pd.read_csv(prefix + "_cand.csv")
    return cand.merge(models[["model", "cat"]], on="model")


def export(clf: HistGradientBoostingClassifier, name: str) -> str:
    nodes = []
    roots = []
    for (pred,) in clf._predictors:
        roots.append(len(nodes))
        base = len(nodes)
        for n in pred.nodes:
            if n["is_leaf"]:
                nodes.append((-1, 0.0, 0, 0, float(n["value"])))
            else:
                nodes.append((int(n["feature_idx"]), float(n["num_threshold"]), base + int(n["left"]),
                              base + int(n["right"]), 0.0))
    lines = [f"// {name}: {len(roots)} trees, {len(nodes)} nodes",
             f"constexpr double k{name}Base = {float(np.ravel(clf._baseline_prediction)[0])!r};",
             f"constexpr uint32_t k{name}Roots[] = {{{', '.join(map(str, roots))}}};",
             f"constexpr LearnedNode k{name}Nodes[] = {{"]
    for f, t, l, r, v in nodes:
        lines.append(f"    {{{f}, {t!r}f, {l}, {r}, {v!r}f}},")
    lines.append("};")
    return "\n".join(lines)


def main() -> None:
    # several training dumps may be given, comma separated (their model ids overlap: keep them apart)
    train = pd.concat([load(p).assign(model=lambda d, k=k: d["model"] + k * 10**7) for k, p in enumerate(sys.argv[1].split(","))])
    test, out = load(sys.argv[2]), sys.argv[3]
    parts = ["// Written by tools/lychee_train.py: do not edit.",
             "// The learned support placement (see learnedSupportPoints in supports.cpp)."]
    for cat in CATEGORIES:
        tr, te = train[train["cat"] == cat], test[test["cat"] == cat]
        w = np.where(tr["label"] == 1, 1.0, KEEP_NEGATIVE)
        clf = HistGradientBoostingClassifier(max_iter=300, max_depth=7, learning_rate=0.08, l2_regularization=1.0,
                                             early_stopping=True, validation_fraction=0.1, random_state=1)
        clf.fit(tr[FEATURES], tr["label"], sample_weight=w)
        p = clf.predict_proba(te[FEATURES])[:, 1]
        wt = np.where(te["label"] == 1, 1.0, KEEP_NEGATIVE)
        print(f"{cat}: train {len(tr)} rows ({tr['label'].mean():.3f} positive), test {len(te)}; "
              f"AUC {roc_auc_score(te['label'], p, sample_weight=wt):.3f}, "
              f"AP {average_precision_score(te['label'], p, sample_weight=wt):.3f}, trees {clf.n_iter_}")
        parts.append(export(clf, "Wheels" if cat == "wheels" else "Other"))
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n\n".join(parts) + "\n")


if __name__ == "__main__":
    main()
