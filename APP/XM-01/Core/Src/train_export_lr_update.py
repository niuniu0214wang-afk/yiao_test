"""Train the cleaned-data LR model and emit a C parameter header."""
import os
import sys

import numpy as np
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import Pipeline
from sklearn.preprocessing import StandardScaler

CAIJI = r"D:\Research Dev\JQ704\caiji"
sys.path.insert(0, CAIJI)
from posture_class_1007_v1 import load, features


def arr1(name, a):
    a = np.asarray(a).reshape(-1)
    return f"static const float {name}[{len(a)}] = {{\n    " + ", ".join(f"{float(v):.9e}f" for v in a) + "\n};\n\n"


def arr2(name, a):
    a = np.asarray(a)
    rows = ["    {" + ", ".join(f"{float(v):.9e}f" for v in row) + "}" for row in a]
    return f"static const float {name}[{a.shape[0]}][{a.shape[1]}] = {{\n" + ",\n".join(rows) + "\n};\n\n"


def main():
    raw, y, groups, _ = load(0)
    if "data_0720:131" in groups:
        raise RuntimeError("data_0720:131 must remain excluded")
    x = np.asarray([features(a, 1) for a in raw], dtype=np.float64)
    model = Pipeline([("scaler", StandardScaler()),
                      ("lr", LogisticRegression(C=1.0, max_iter=3000, class_weight="balanced"))])
    model.fit(x, y)
    scaler = model.named_steps["scaler"]
    lr = model.named_steps["lr"]
    text = """/* Auto-generated from cleaned data after excluding data_0720:131.
 * Model: 7-D normalized central moments + StandardScaler + LR(C=1, balanced).
 * Labels: 0=仰卧, 1=左侧卧, 2=右侧卧.
 */
#ifndef POSTURE_LR_PARAMS_H
#define POSTURE_LR_PARAMS_H
#define LR_N_FEATURES 7
#define LR_N_CLASSES 3
"""
    text += arr1("g_lr_update_scaler_mean", scaler.mean_)
    text += arr1("g_lr_update_scaler_scale", scaler.scale_)
    text += arr2("g_lr_update_coef", lr.coef_)
    text += arr1("g_lr_update_intercept", lr.intercept_)
    text += "#endif /* POSTURE_LR_PARAMS_H */\n"
    # Keep generated parameters with the other firmware headers so both Keil
    # and host builds resolve the same include.
    out = os.path.join(os.path.dirname(__file__), "..", "Inc", "posture_lr_params.h")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("frames", len(y), "groups", len(np.unique(groups)), "train_accuracy", model.score(x, y))
    print("saved", out)
    print("coef", lr.coef_.shape, "intercept", lr.intercept_)


if __name__ == "__main__":
    main()
