"""Length regression on confirmed Hi3861 events. Each measured walk is one label."""

from dataclasses import dataclass
from io import StringIO
from pathlib import Path
import subprocess

import numpy as np
import pandas as pd

DEFAULT = np.array([0.0, 1.0, 0.12])
WALK = {"walk", "slow_walk", "short_step", "start_stop"}
STATIC = {"turn", "shake", "stop"}
FEATURES = ["weinberg_m", "cadence_offset_hz"]


@dataclass
class Trial:
    file: str
    subject: str
    activity: str
    role: str
    steps: float
    distance: float
    events: pd.DataFrame
    continuous: bool

    @property
    def matched(self):
        return (self.activity in WALK and self.continuous and self.steps > 0
                and self.steps == len(self.events) and np.isfinite(self.distance))

    @property
    def x(self):
        return self.events[FEATURES].to_numpy(dtype=float)


def extract(df, executable):
    # Never silently replace partial board telemetry with a different counter.
    board = ["mv", "mvp", "steps", "step_ts", "step_span"]
    live = any(k in df and df[k].notna().any() for k in board[2:])
    cols = (["ts"] + board if live else
            ["timestamp_ms", "ax", "ay", "az", "gz", "roll", "pitch"])
    data = df[cols].astype(float).copy()
    if len(data) < 2 or not np.isfinite(data.to_numpy()).all():
        raise ValueError("采集数据为空或存在不完整的传感器字段")
    for col in (["ts", "mv", "steps", "step_ts"] if live else ["timestamp_ms"]):
        v = data[col]
        if not (v.between(0, 2**32 - 1) & (v == np.floor(v))).all():
            raise ValueError(f"无效的无符号整数字段 {col}")
        data[col] = v.astype("int64")
    dt = np.diff(data.iloc[:, 0])
    continuous = bool(((dt > 0) & (dt <= 200)).all())
    if live:
        if not (data.mv.isin([0, 1]) & data.mvp.between(0, 1) & (data.step_span >= 0)).all():
            raise ValueError("开发板步态字段超出范围")
        continuous &= bool(data.steps.diff().dropna().isin([0, 1]).all())
        if "seq" in df and df.seq.notna().any():
            links = pd.to_numeric(df.seq, errors="coerce").diff().iloc[1:]
            continuous &= bool((links == 1).all())
    elif not 17 <= np.median(dt) <= 24:
        raise ValueError("无板端计步字段时，只支持约 50 Hz 的原始记录")
    run = subprocess.run([str(Path(executable).resolve()), "udp" if live else "imu"],
                         input=data.to_csv(index=False, header=False, sep=" "),
                         capture_output=True, text=True, check=True)
    events = pd.read_csv(StringIO(run.stdout))
    events["source"] = "udp" if live else "firmware_replay"
    if live:
        continuous &= len(events) == data.steps.iloc[-1] - data.steps.iloc[0]
    return events, continuous


def read_trials(manifest, executable):
    trials, sessions, paths = [], set(), set()
    for row in pd.read_csv(manifest, dtype={"subject_id": str}).itertuples(index=False):
        path = (manifest.parent / "raw" / row.file).resolve()
        df = pd.read_csv(path, dtype={"subject_id": str, "session_id": str})
        if df.empty or df.session_id.isna().any() or df.session_id.nunique() != 1:
            raise ValueError(f"{path}: 每个文件需有唯一 session_id")
        key = (row.subject_id, df.session_id.iloc[0])
        if path in paths or key in sessions:
            raise ValueError(f"{path}: 文件或场次重复")
        paths.add(path)
        sessions.add(key)
        role = getattr(row, "role", "fit")
        role = "fit" if pd.isna(role) else role
        if (role not in {"fit", "calibration", "test"} or row.activity not in WALK | STATIC
                or not (df.subject_id == row.subject_id).all() or not (df.activity == row.activity).all()
                or getattr(row, "mount", "waist") != "waist"):
            raise ValueError(f"{path}: 核对人员、腰部安装、动作和 role")
        n, d = float(row.true_steps), float(row.true_distance_m)
        if row.activity in WALK:
            if (not np.isnan(n) and (not n.is_integer() or n <= 0)
                    or not np.isnan(d) and not 0 < d < np.inf
                    or n > 0 and d > 0 and not 0.20 <= d/n <= 0.95):
                raise ValueError(f"{path}: 检查实测步数和距离（米）")
        elif role == "calibration" or n != 0 or d != 0:
            raise ValueError(f"{path}: 原地记录应当为 0 步、0 米，只用于误步评估")
        events, continuous = extract(df, executable)
        trials.append(Trial(row.file, row.subject_id, row.activity, role, n, d, events, continuous))
    if not trials:
        raise ValueError("清单为空")
    return trials


def predict(x, weights, scale=1.0):
    if weights is None:
        legacy = 0.31 + 0.5 * np.clip(x[:, 0], 0.20, 0.95) + 0.04 * x[:, 1]
        raw = np.minimum(x @ DEFAULT[1:], legacy)
    else:
        raw = weights[0] + x @ weights[1:]
    return np.clip(scale * np.clip(raw, 0.20, 0.95), 0.20, 0.95)


def fit(trials, alpha=0.05):
    # Free intercept. Shrink slopes towards the physical baseline, not zero.
    if len(trials) < 3 or not all(t.matched and t.role == "fit" for t in trials):
        raise ValueError("岭回归至少需要三趟步数吻合、标注完整、连续的 fit 直行记录")
    x = np.stack([t.x.mean(axis=0) for t in trials])
    y = np.array([t.distance / t.steps for t in trials])
    xc = x - x.mean(axis=0)
    slope = np.linalg.solve(xc.T @ xc + alpha * np.eye(2), xc.T @ (y-y.mean()) + alpha * DEFAULT[1:])
    return np.r_[y.mean() - x.mean(axis=0) @ slope, slope]


def calibrate(trials, weights):
    if (not trials or len({t.subject for t in trials}) != 1
            or not all(t.role == "calibration" and t.matched for t in trials)):
        raise ValueError("请提供同一人的独立 calibration 直行记录，核对实测距离、步数和断流情况")
    scale = sum(t.distance for t in trials) / sum(predict(t.x, weights).sum() for t in trials)
    if not 0.5 <= scale <= 2.0:
        raise ValueError("标定倍率超出 0.5～2，请检查步数和实测距离")
    return float(scale)


def validation_folds(trials):
    subjects = {t.subject for t in trials}
    groups = [t.subject for t in trials] if len(subjects) > 1 else list(range(len(trials)))
    for group in sorted(set(groups)):
        train = [t for t, g in zip(trials, groups) if g != group]
        test = [t for t, g in zip(trials, groups) if g == group]
        if len(train) >= 3:
            yield train, test


def tune_alpha(trials):
    folds = list(validation_folds(trials))
    if not folds:
        return 0.05
    scores = {}
    for alpha in (0.001, 0.01, 0.05, 0.2):
        errors = []
        for train, validation in folds:
            weights = fit(train, alpha)
            errors.extend(abs(predict(t.x, weights).mean() - t.distance/t.steps) for t in validation)
        scores[alpha] = np.mean(errors)
    return min(scores, key=scores.get)


def compare(train, test, calibration, compare_xgb=False):
    board = fit(train, tune_alpha(train))
    amp = np.array([t.x[:, 0].mean() for t in train])
    truth = np.array([t.distance/t.steps for t in train])
    k = float(amp @ truth / (amp @ amp))
    scales = {}
    for subject in {t.subject for t in calibration if t.matched}:
        scales[subject] = calibrate([t for t in calibration if t.subject == subject and t.matched], board)
    tree = None
    if compare_xgb:
        from xgboost import XGBRegressor
        tree = XGBRegressor(n_estimators=64, max_depth=2, learning_rate=0.08, n_jobs=1, random_state=42)
        tree.fit(np.stack([t.x.mean(axis=0) for t in train]), truth)
    rows = []
    for t in test:
        predictions = {
            "fixed": 0.62 * len(t.events),
            "legacy": t.events.legacy_m.sum(),
            "weinberg": predict(t.x, np.array([0, k, 0])).sum(),
            "default": t.events.default_m.sum(),
            "ridge": predict(t.x, board).sum(),
        }
        if t.subject in scales:
            predictions["personal"] = predict(t.x, board, scales[t.subject]).sum()
        if tree is not None and t.matched:
            # XGBoost has a route-average label. It can be evaluated at route
            # level, but predictions from individual footfalls are unvalidated.
            predictions["xgboost_route"] = np.clip(tree.predict(t.x.mean(axis=0, keepdims=True))[0],
                                                  0.20, 0.95) * len(t.events)
        for name, distance in predictions.items():
            rows.append({
                "file": t.file, "subject": t.subject, "activity": t.activity, "model": name,
                "estimated_steps": len(t.events), "true_steps": t.steps,
                "estimated_m": distance, "true_m": t.distance,
                "distance_abs_error_m": abs(distance - t.distance),
                "distance_abs_error_pct": 100 * abs(distance - t.distance) / t.distance
                if t.distance > 0 else np.nan,
                "mean_step_abs_error_cm": 100 * abs(distance - t.distance) / t.steps if t.matched else np.nan,
            })
    return rows
