#!/usr/bin/env python3
"""Compute ROC/AUC, FAR/FRR/EER and 10-fold CV threshold calibration on LFW 6,000-pair CSVs."""
import csv
import json
import sys
from pathlib import Path
import numpy as np


def load_csv(path: Path):
    with path.open("r", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def compute_roc_eer(scores, labels, higher_is_same: bool):
    s = np.asarray(scores, dtype=np.float64)
    y = np.asarray(labels, dtype=np.int32)
    s_ord = s if higher_is_same else -s
    order = np.argsort(-s_ord, kind="mergesort")
    s_sorted = s_ord[order]
    y_sorted = y[order]

    P = int(np.sum(y == 1))
    N = int(np.sum(y == 0))
    tps = np.cumsum(y_sorted == 1)
    fps = np.cumsum(y_sorted == 0)
    distinct = np.where(np.diff(s_sorted) != 0)[0]
    idxs = np.r_[distinct, len(s_sorted) - 1]

    tp = np.r_[0, tps[idxs]]
    fp = np.r_[0, fps[idxs]]
    tpr = tp / P
    fpr = fp / N
    fnr = 1.0 - tpr
    trapz_fn = getattr(np, "trapezoid", None) or np.trapz
    auc = float(trapz_fn(tpr, fpr))

    orig_sorted = s[order]
    thresh_vals = orig_sorted[idxs]
    eer_idx = int(np.argmin(np.abs(fpr - fnr)))
    eer = float(0.5 * (fpr[eer_idx] + fnr[eer_idx]))
    eer_thresh = float(thresh_vals[max(0, eer_idx - 1)])

    accs = (tp + (N - fp)) / (P + N)
    best_idx = int(np.argmax(accs))
    return {
        "auc": auc,
        "eer": eer,
        "eer_threshold": eer_thresh,
        "best_accuracy": float(accs[best_idx]),
        "best_accuracy_threshold": float(thresh_vals[max(0, best_idx - 1)]),
    }


def ten_fold_cv(scored_rows, field: str, higher_is_same: bool):
    folds = []
    for test_fold in range(1, 11):
        tr = [r for r in scored_rows if int(r["fold"]) != test_fold]
        te = [r for r in scored_rows if int(r["fold"]) == test_fold]
        roc_tr = compute_roc_eer(
            [float(r[field]) for r in tr],
            [int(r["same"]) for r in tr],
            higher_is_same,
        )
        th = roc_tr["best_accuracy_threshold"]
        te_s = np.array([float(r[field]) for r in te], dtype=np.float64)
        te_y = np.array([int(r["same"]) for r in te], dtype=np.int32)
        pred = (te_s >= th) if higher_is_same else (te_s <= th)
        tp = int(np.sum((pred == 1) & (te_y == 1)))
        tn = int(np.sum((pred == 0) & (te_y == 0)))
        fp = int(np.sum((pred == 1) & (te_y == 0)))
        fn = int(np.sum((pred == 0) & (te_y == 1)))
        folds.append({
            "fold": test_fold,
            "selected_threshold": th,
            "scored": len(te_y),
            "tp": tp, "tn": tn, "fp": fp, "fn": fn,
            "accuracy": (tp + tn) / len(te_y),
            "far": fp / (fp + tn),
            "frr": fn / (fn + tp),
        })
    return {
        "cv_mean_accuracy": float(np.mean([f["accuracy"] for f in folds])),
        "cv_std_accuracy": float(np.std([f["accuracy"] for f in folds], ddof=1)),
        "cv_mean_far": float(np.mean([f["far"] for f in folds])),
        "cv_mean_frr": float(np.mean([f["frr"] for f in folds])),
        "cv_mean_threshold": float(np.mean([f["selected_threshold"] for f in folds])),
        "cv_std_threshold": float(np.std([f["selected_threshold"] for f in folds], ddof=1)),
        "folds": folds,
    }


def main():
    root = Path(__file__).resolve().parents[1]
    cpp_csv = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "results/lfw6000.csv"
    py5_csv = Path(sys.argv[2]) if len(sys.argv) > 2 else root / "results/lfw6000_control5.csv"
    out_json = Path(sys.argv[3]) if len(sys.argv) > 3 else root / "results/v1.0/lfw6000_roc_eer_summary.json"

    rows_cpp = [r for r in load_csv(cpp_csv) if r["status"] == "ok"]
    rows_py5 = [r for r in load_csv(py5_csv) if r["status"] == "ok"]
    summary = {
        "cpp68_scored": len(rows_cpp),
        "py5_scored": len(rows_py5),
        "cpp68_euclidean_roc": compute_roc_eer([float(r["euclidean128"]) for r in rows_cpp], [int(r["same"]) for r in rows_cpp], False),
        "cpp68_cosine_roc": compute_roc_eer([float(r["cosine128"]) for r in rows_cpp], [int(r["same"]) for r in rows_cpp], True),
        "py5_euclidean_roc": compute_roc_eer([float(r["euclidean128"]) for r in rows_py5], [int(r["same"]) for r in rows_py5], False),
        "py5_cosine_roc": compute_roc_eer([float(r["cosine128"]) for r in rows_py5], [int(r["same"]) for r in rows_py5], True),
        "cpp68_euclidean_10fold_cv": ten_fold_cv(rows_cpp, "euclidean128", False),
        "cpp68_cosine_10fold_cv": ten_fold_cv(rows_cpp, "cosine128", True),
    }
    out_json.parent.mkdir(parents=True, exist_ok=True)
    out_json.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(f"Wrote calibrated LFW ROC/EER summary to {out_json}")


if __name__ == "__main__":
    main()
