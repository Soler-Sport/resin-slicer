"""Trains Олежка, the learned support placement for all models, on `rs_cli lyscand` output and writes it into the program.

    python tools/oleg_train.py <train prefix>[,...] <test prefix>[,...] <out .inc> [<projects to keep .txt>]

With the last argument only the projects listed there (one .lys path a line) are learned and tested on, e.g. the
recent ones, whose supports are set the way people set them now.

One classifier saying how likely people put a tip at a candidate point (all categories together: the features of
the whole model tell a wheel from the rest), and regressors for the size of the support people put there (contact
and tip diameters, tip length), trained on the points that have a tip, and whether that tip gets a break point and how
wide (a classifier and a regressor on the tips that have one). Gradient-boosted trees written as C++
arrays (core/src/oleg_model.inc), read by learnedSupportPoints with LearnedSet::Oleg. The file also holds one
candidate with the scores these trees give it here, which the tests check the C++ side against.
"""
import sys

import numpy as np
import pandas as pd
from sklearn.ensemble import HistGradientBoostingClassifier, HistGradientBoostingRegressor
from sklearn.metrics import average_precision_score, roc_auc_score

from lychee_train import KEEP_NEGATIVE, category, export

FEATURES = [f"f{i}" for i in range(24)]
# the size of the support people put at a tip (its base diameter the features tell no better than its median)
SIZES = [("contactD", "OlegContact"), ("tipD", "OlegTip"), ("tipLength", "OlegTipLength")]
SIZE_ROWS = 400_000  # positives the size regressors learn on (sampled)
SEED = 1


def load(prefixes: str, keep: set | None) -> pd.DataFrame:
    parts = []
    for k, prefix in enumerate(prefixes.split(",")):
        models = pd.read_csv(prefix + "_cmodels.csv")
        if keep is not None:
            models = models[models["file"].isin(keep)]
        models["cat"] = models["file"].map(category)
        # copies of one model stored as separate meshes in a project: once is enough
        models = models.drop_duplicates(["file", "tris", "tips", "candidates"])
        cand = pd.read_csv(prefix + "_cand.csv", dtype={f: np.float32 for f in FEATURES})
        parts.append(cand.merge(models[["model", "cat"]], on="model").assign(model=lambda d, k=k: d["model"] + k * 10**7))
    return pd.concat(parts, ignore_index=True)


def main() -> None:
    keep = set(open(sys.argv[4], encoding="utf-8").read().splitlines()) - {""} if len(sys.argv) > 4 else None
    train, test, out = load(sys.argv[1], keep), load(sys.argv[2], keep), sys.argv[3]
    print(f"train {len(train)} rows, {train['model'].nunique()} models; test {len(test)} rows")
    parts = ["// Written by tools/oleg_train.py: do not edit.",
             "// Олежка, the learned support placement (see learnedSupportPoints in supports.cpp)."]
    w = np.where(train["label"] == 1, 1.0, KEEP_NEGATIVE)
    clf = HistGradientBoostingClassifier(max_iter=400, max_depth=8, learning_rate=0.08, l2_regularization=1.0,
                                         early_stopping=True, validation_fraction=0.1, random_state=SEED)
    clf.fit(train[FEATURES], train["label"], sample_weight=w)
    for cat in ["wheels", "other"]:
        te = test[test["cat"] == cat]
        p = clf.predict_proba(te[FEATURES])[:, 1]
        wt = np.where(te["label"] == 1, 1.0, KEEP_NEGATIVE)
        print(f"points {cat}: AUC {roc_auc_score(te['label'], p, sample_weight=wt):.3f}, "
              f"AP {average_precision_score(te['label'], p, sample_weight=wt):.3f}, trees {clf.n_iter_}")
    parts.append(export(clf, "OlegPoint"))

    pos = train[train["label"] == 1].sample(n=min(SIZE_ROWS, int(train["label"].sum())), random_state=SEED)
    tpos = test[test["label"] == 1]
    regs = []
    for col, name in SIZES:
        reg = HistGradientBoostingRegressor(max_iter=150, max_depth=6, learning_rate=0.1, l2_regularization=1.0,
                                            early_stopping=True, validation_fraction=0.1, random_state=SEED)
        reg.fit(pos[FEATURES], pos[col])
        err = np.abs(reg.predict(tpos[FEATURES]) - tpos[col]).mean()
        print(f"{col}: test mean error {err:.3f} mm (the median alone: {np.abs(tpos[col] - pos[col].median()).mean():.3f})")
        parts.append(export(reg, name))
        regs.append(reg)

    # the break point (lyscand's breakD, 0: none): whether people give the tip one, then how wide it is
    has, thas = pos["breakD"] > 0, tpos["breakD"] > 0
    brk = HistGradientBoostingClassifier(max_iter=200, max_depth=6, learning_rate=0.1, l2_regularization=1.0,
                                         early_stopping=True, validation_fraction=0.1, random_state=SEED)
    brk.fit(pos[FEATURES], has)
    pb = brk.predict_proba(tpos[FEATURES])[:, 1]
    print(f"break point: test AUC {roc_auc_score(thas, pb):.3f}, right {((pb >= 0.5) == thas).mean():.3f} "
          f"(the majority alone: {max(thas.mean(), 1 - thas.mean()):.3f}), share {thas.mean():.3f}")
    parts.append(export(brk, "OlegBreak"))
    breg = HistGradientBoostingRegressor(max_iter=150, max_depth=6, learning_rate=0.1, l2_regularization=1.0,
                                         early_stopping=True, validation_fraction=0.1, random_state=SEED)
    breg.fit(pos.loc[has, FEATURES], pos.loc[has, "breakD"])
    err = np.abs(breg.predict(tpos.loc[thas, FEATURES]) - tpos.loc[thas, "breakD"]).mean()
    print(f"breakD: test mean error {err:.3f} mm (the median alone: "
          f"{np.abs(tpos.loc[thas, 'breakD'] - pos.loc[has, 'breakD'].median()).mean():.3f})")
    parts.append(export(breg, "OlegBreakD"))

    # one positive of the test set: the C++ trees must give it the same scores
    row = tpos[FEATURES].iloc[[len(tpos) // 2]]
    vals = ([float(clf.predict_proba(row)[0, 1])] + [float(r.predict(row)[0]) for r in regs] +
            [float(brk.predict_proba(row)[0, 1]), float(breg.predict(row)[0])])
    parts.append("constexpr float kOlegCheckFeatures[] = {" + ", ".join(f"{v!r}f" for v in row.iloc[0]) + "};\n"
                 "constexpr double kOlegCheckScores[] = {" + ", ".join(map(repr, vals)) + "};")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n\n".join(parts) + "\n")


if __name__ == "__main__":
    main()
