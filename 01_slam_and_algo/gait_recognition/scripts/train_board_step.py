"""Audit data, compare step-length estimators and export a Qt model."""

import argparse
import json
from pathlib import Path
import subprocess
import sys

import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gait_model.board_step import (
    DEFAULT, WALK, calibrate, compare, fit, read_trials, tune_alpha, validation_folds,
)


def run(args):
    trials = read_trials(args.manifest, args.replay)
    args.out.mkdir(parents=True, exist_ok=True)
    audit = pd.DataFrame([{
        "file": t.file, "subject": t.subject, "activity": t.activity, "role": t.role,
        "continuous": t.continuous, "count_matches": t.matched,
        "steps": len(t.events), "true_steps": t.steps, "true_distance_m": t.distance,
        "default_distance_m": t.events.default_m.sum(), "legacy_distance_m": t.events.legacy_m.sum(),
        "source": t.events.source.iloc[0] if len(t.events) else "",
    } for t in trials])
    audit.to_csv(args.out / "audit.csv", index=False, encoding="utf-8-sig")
    events = [t.events.assign(file=t.file, subject=t.subject, activity=t.activity)
              for t in trials if not t.events.empty]
    all_events = pd.concat(events, ignore_index=True) if events else trials[0].events.assign(
        file="", subject="", activity="")
    all_events.to_csv(args.out / "events.csv", index=False)

    train = [t for t in trials if t.matched and t.role == "fit"]
    calibration = [t for t in trials if t.role == "calibration"]
    test = [t for t in trials if t.role == "test"]
    if args.calibrate and not any(t.subject == args.calibrate for t in calibration):
        raise ValueError("指定人员没有 role=calibration 的记录")
    walking = audit[audit.activity.isin(WALK)]
    static = audit[~audit.activity.isin(WALK)]
    summary = {
        "sessions": len(trials), "walking_sessions": len(walking), "fit_sessions": len(train),
        "walking_without_distance_or_count": walking.loc[
            walking[["true_steps", "true_distance_m"]].isna().any(axis=1), "file"].tolist(),
        "stationary_steps": int(static.steps.sum()),
        "stationary_default_distance_m": float(static.default_distance_m.sum()),
        "stationary_legacy_distance_m": float(static.legacy_distance_m.sum()),
        "fit_status": "waiting_for_measured_walks",
        "evaluation": "unavailable",
    }
    weights = scale = None
    if len(train) >= 3:
        alpha = tune_alpha(train)
        weights = fit(train, alpha)
        if any(abs(w) > 2 for w in weights):
            raise ValueError("岭回归参数超出部署范围，请检查距离标注和步态覆盖")
        summary.update(fit_status="fitted", alpha=alpha, weights=weights.tolist())
        if test:
            rows = compare(train, test, calibration, args.xgboost)
            summary["evaluation"] = "held_out_test"
        else:
            rows = [r for a, b in validation_folds(train)
                    for r in compare(a, b, calibration, args.xgboost)]
            if rows:
                summary["evaluation"] = ("leave_one_subject_out" if len({t.subject for t in train}) > 1
                                         else "leave_one_session_out")
        if rows:
            scores = pd.DataFrame(rows)
            scores.to_csv(args.out / "comparison.csv", index=False, encoding="utf-8-sig")
            walking_scores = scores[scores.activity.isin(WALK)]
            summary["comparison"] = json.loads(walking_scores.groupby("model")[
                ["distance_abs_error_m", "distance_abs_error_pct", "mean_step_abs_error_cm"]
            ].mean().to_json(orient="index"))
    if args.calibrate:
        scale = calibrate([t for t in calibration if t.subject == args.calibrate], weights)
        summary.update(calibrated_subject=args.calibrate, personal_scale=scale)
    if weights is not None or scale is not None:
        payload = {
            "type": "hi3861_step_v2", "fitted": weights is not None,
            "weights": (weights if weights is not None else DEFAULT).tolist(),
            "personal_scale": scale if scale is not None else 1.0,
            "subject": args.calibrate, "fit_sessions": len(train),
        }
        output = args.out / "board_step_length.json"
        temporary = output.with_suffix(".tmp")
        temporary.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        temporary.replace(output)
    summary["model_written"] = weights is not None or scale is not None
    (args.out / "report.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n",
                                         encoding="utf-8")
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--replay", type=Path, required=True, help="CMake target board_step_replay")
    parser.add_argument("--out", type=Path, required=True, help="独立的实验输出目录")
    parser.add_argument("--calibrate", metavar="SUBJECT", help="使用独立标定趟生成个人倍率")
    parser.add_argument("--xgboost", action="store_true", help="比较整趟平均步长的 XGBoost 模型")
    try:
        print(json.dumps(run(parser.parse_args()), indent=2, ensure_ascii=False))
    except (ValueError, OSError, ImportError, subprocess.CalledProcessError) as exc:
        parser.exit(2, f"{exc}\n")
