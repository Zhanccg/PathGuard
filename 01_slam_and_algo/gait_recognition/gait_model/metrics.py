"""Honest competition metrics: raw step-count error (full + active), 1-to-1 timestamp matching, and zero-label guards."""

from typing import Dict, List, Optional, Tuple
import numpy as np
from sklearn.metrics import accuracy_score, confusion_matrix, f1_score, precision_score, recall_score

from .constants import ACTIVITIES, ACTIVITY_TO_ID, NEGATIVE_STEP_ACTIVITIES
from .preprocessing import SessionGroundTruth


def decode_online_step_counts(
    pred_act: np.ndarray,
    pred_step_prob: np.ndarray,
    session_ids: np.ndarray,
    end_timestamps_ms: np.ndarray,
    prob_threshold: float = 0.50,
    min_step_interval_sec: float = 0.26,
    short_step_interval_sec: float = 0.21,
) -> np.ndarray:
    """Apply online refractory-period + activity-gating decoding per session (matches deployment!)."""
    suppress_ids = {ACTIVITY_TO_ID[a] for a in NEGATIVE_STEP_ACTIVITIES}
    short_step_id = ACTIVITY_TO_ID["short_step"]
    decoded = np.zeros(len(pred_step_prob), dtype=np.int64)

    for sess in np.unique(session_ids):
        idxs = np.where(session_ids == sess)[0]
        order = np.argsort(end_timestamps_ms[idxs])
        idxs = idxs[order]
        last_step_ms = -1e12

        for k in idxs:
            act_id = int(pred_act[k])
            if act_id in suppress_ids:
                continue
            if float(pred_step_prob[k]) < prob_threshold:
                continue
            min_gap_ms = (
                short_step_interval_sec if act_id == short_step_id else min_step_interval_sec
            ) * 1000.0
            ts = float(end_timestamps_ms[k])
            if (ts - last_step_ms) >= min_gap_ms:
                decoded[k] = 1
                last_step_ms = ts

    return decoded


def match_step_timestamps_1to1(
    true_ts_ms: np.ndarray,
    pred_ts_ms: np.ndarray,
    tolerance_ms: float = 150.0,
) -> Tuple[int, int, int]:
    """Greedy nearest-neighbor 1-to-1 timestamp matching within ±tolerance_ms.

    Returns (tp, fp, fn). Every ground-truth step and every predicted step is matched AT MOST ONCE.
    """
    t_arr = np.sort(np.asarray(true_ts_ms, dtype=np.float64))
    p_arr = np.sort(np.asarray(pred_ts_ms, dtype=np.float64))
    if len(t_arr) == 0:
        return 0, len(p_arr), 0
    if len(p_arr) == 0:
        return 0, 0, len(t_arr)

    # Build all candidate pairs within tolerance, match closest pairs first
    pairs: List[Tuple[float, int, int]] = []
    for ti, tv in enumerate(t_arr):
        for pi, pv in enumerate(p_arr):
            diff = abs(pv - tv)
            if diff <= tolerance_ms:
                pairs.append((diff, ti, pi))
    pairs.sort(key=lambda x: x[0])

    used_t = set()
    used_p = set()
    tp = 0
    for _, ti, pi in pairs:
        if ti not in used_t and pi not in used_p:
            used_t.add(ti)
            used_p.add(pi)
            tp += 1

    fp = len(p_arr) - tp
    fn = len(t_arr) - tp
    return tp, fp, fn


def evaluate_predictions(
    y_act_true: np.ndarray,
    y_act_pred: np.ndarray,
    y_step_true: np.ndarray,
    y_step_prob: np.ndarray,
    session_ids: np.ndarray,
    end_timestamps_ms: np.ndarray,
    session_truth: Optional[Dict[str, SessionGroundTruth]] = None,
    stride_sec: float = 0.1,
    prob_threshold: float = 0.50,
    min_step_interval_sec: float = 0.26,
    short_step_interval_sec: float = 0.21,
    step_match_tolerance_ms: float = 150.0,
) -> Dict:
    """Compute honest competition metrics using untruncated raw ground-truth step_markers.

    Explicitly separates:
      1. Full-session step error (compared against ALL raw annotated step_markers, including startup warmup).
      2. Active-region step error (excluding steps before the first full window, reporting warmup_missed_steps).
      3. 1-to-1 timestamp-matched step F1 (±150ms tolerance) + window-level step F1.
      4. Zero-label safety: if total_raw_steps == 0, returns None instead of fake 0.00% error!
    """
    labels_all = list(range(len(ACTIVITIES)))
    acc = float(accuracy_score(y_act_true, y_act_pred))
    macro_f1 = float(f1_score(y_act_true, y_act_pred, labels=labels_all, average="macro", zero_division=0))
    per_class_f1_arr = f1_score(y_act_true, y_act_pred, labels=labels_all, average=None, zero_division=0)
    per_class_f1 = {ACTIVITIES[i]: round(float(per_class_f1_arr[i]), 4) for i in range(len(ACTIVITIES))}
    cm = confusion_matrix(y_act_true, y_act_pred, labels=labels_all).tolist()

    # Window-level decoded predictions
    y_step_bin_true = (y_step_true >= 0.5).astype(np.int64)
    y_step_decoded = decode_online_step_counts(
        y_act_pred,
        y_step_prob,
        session_ids,
        end_timestamps_ms,
        prob_threshold=prob_threshold,
        min_step_interval_sec=min_step_interval_sec,
        short_step_interval_sec=short_step_interval_sec,
    )
    win_step_prec = float(precision_score(y_step_bin_true, y_step_decoded, zero_division=0))
    win_step_rec = float(recall_score(y_step_bin_true, y_step_decoded, zero_division=0))
    win_step_f1 = float(f1_score(y_step_bin_true, y_step_decoded, zero_division=0))

    # Session-level full-journey vs active-region step counting + 1-to-1 timestamp matching
    full_abs_errors: List[float] = []
    full_pct_errors: List[float] = []
    active_abs_errors: List[float] = []
    active_pct_errors: List[float] = []

    total_raw_steps = 0
    total_warmup_steps = 0
    total_active_true_steps = 0
    total_pred_steps_on_stepping = 0

    matched_tp_active, matched_fp_active, matched_fn_active = 0, 0, 0
    matched_tp_full, matched_fp_full, matched_fn_full = 0, 0, 0

    for sess in np.unique(session_ids):
        sess_key = str(sess)
        mask = session_ids == sess
        win_ends = end_timestamps_ms[mask]
        # Center of tail detection interval is roughly end_ts - 0.5 * stride_sec
        pred_ts = win_ends[y_step_decoded[mask] == 1] - 0.5 * stride_sec * 1000.0
        pred_cnt = int(len(pred_ts))

        if session_truth is not None and sess_key in session_truth:
            gt = session_truth[sess_key]
            min_end = float(np.min(win_ends))
            max_end = float(np.max(win_ends))
            is_full_session = min_end <= (gt.first_window_end_ms + 1.0)
            if is_full_session:
                raw_ts = gt.raw_step_timestamps_ms
                active_ts = gt.active_step_timestamps_ms
                warmup_cnt = int(gt.warmup_step_count)
            else:
                # Partial temporal slice (e.g. guarded 15% tail validation in deployment retraining):
                # evaluate strictly against ground-truth steps lying inside this slice's tail span!
                slice_start_ms = min_end - stride_sec * 1000.0
                slice_mask = (gt.raw_step_timestamps_ms >= (slice_start_ms - 10.0)) & (
                    gt.raw_step_timestamps_ms <= (max_end + 10.0)
                )
                active_ts = gt.raw_step_timestamps_ms[slice_mask]
                raw_ts = active_ts
                warmup_cnt = 0
        else:
            # Fallback if called without session_truth
            active_ts = win_ends[y_step_bin_true[mask] == 1] - 0.5 * stride_sec * 1000.0
            raw_ts = active_ts
            warmup_cnt = 0

        tp_a, fp_a, fn_a = match_step_timestamps_1to1(active_ts, pred_ts, tolerance_ms=step_match_tolerance_ms)
        matched_tp_active += tp_a
        matched_fp_active += fp_a
        matched_fn_active += fn_a

        tp_f, fp_f, fn_f = match_step_timestamps_1to1(raw_ts, pred_ts, tolerance_ms=step_match_tolerance_ms)
        matched_tp_full += tp_f
        matched_fp_full += fp_f
        matched_fn_full += fn_f

        raw_cnt = int(len(raw_ts))
        active_cnt = int(len(active_ts))
        if raw_cnt > 0:
            total_raw_steps += raw_cnt
            total_warmup_steps += warmup_cnt
            total_active_true_steps += active_cnt
            total_pred_steps_on_stepping += pred_cnt

            err_full = abs(pred_cnt - raw_cnt)
            full_abs_errors.append(float(err_full))
            full_pct_errors.append(100.0 * err_full / float(raw_cnt))

            if active_cnt > 0:
                err_act = abs(pred_cnt - active_cnt)
                active_abs_errors.append(float(err_act))
                active_pct_errors.append(100.0 * err_act / float(active_cnt))

    # Zero-label guard: NEVER fabricate 0.00% error when no ground-truth steps exist!
    has_step_gt = total_raw_steps > 0
    full_mae: Optional[float] = round(float(np.mean(full_abs_errors)), 2) if has_step_gt else None
    full_mape: Optional[float] = round(float(np.mean(full_pct_errors)), 2) if has_step_gt else None
    full_total_err: Optional[float] = (
        round(100.0 * abs(total_pred_steps_on_stepping - total_raw_steps) / float(total_raw_steps), 2)
        if has_step_gt else None
    )
    active_mae: Optional[float] = round(float(np.mean(active_abs_errors)), 2) if active_abs_errors else None
    active_mape: Optional[float] = round(float(np.mean(active_pct_errors)), 2) if active_pct_errors else None

    def _prf(tp: int, fp: int, fn: int) -> Tuple[Optional[float], Optional[float], Optional[float]]:
        if (tp + fn) == 0:
            return None, None, None
        p = tp / max(1, tp + fp)
        r = tp / max(1, tp + fn)
        f1 = (2.0 * p * r / (p + r)) if (p + r) > 0 else 0.0
        return round(p, 4), round(r, 4), round(f1, 4)

    m_prec_a, m_rec_a, m_f1_a = _prf(matched_tp_active, matched_fp_active, matched_fn_active)
    m_prec_f, m_rec_f, m_f1_f = _prf(matched_tp_full, matched_fp_full, matched_fn_full)

    # False-step rate specifically on stop & shake negative samples
    neg_ids = [ACTIVITY_TO_ID[a] for a in NEGATIVE_STEP_ACTIVITIES]
    neg_mask = np.isin(y_act_true, neg_ids)
    neg_windows = int(np.sum(neg_mask))
    neg_false_steps = int(np.sum(y_step_decoded[neg_mask]))
    neg_minutes = (neg_windows * stride_sec) / 60.0
    false_step_rate_pct = 100.0 * neg_false_steps / max(1, neg_windows)
    false_steps_per_min = neg_false_steps / max(neg_minutes, 1e-6)

    stop_mask = y_act_true == ACTIVITY_TO_ID["stop"]
    stop_false_steps = int(np.sum(y_step_decoded[stop_mask]))
    stop_false_rate_pct = 100.0 * stop_false_steps / max(1, int(np.sum(stop_mask)))

    return {
        "activity_accuracy": round(acc, 4),
        "activity_macro_f1": round(macro_f1, 4),
        "per_class_f1": per_class_f1,
        # Exact 1-to-1 timestamp matched step F1 (±150ms)
        "matched_step_precision_active": m_prec_a,
        "matched_step_recall_active": m_rec_a,
        "matched_step_f1_active": m_f1_a,
        "matched_step_f1_full": m_f1_f,
        # Window-level step F1 (for training diagnostics)
        "window_step_precision": round(win_step_prec, 4),
        "window_step_recall": round(win_step_rec, 4),
        "step_event_f1": m_f1_a if m_f1_a is not None else round(win_step_f1, 4),
        # Honest dual-scope step counting errors
        "has_step_ground_truth": has_step_gt,
        "total_raw_steps": total_raw_steps,
        "warmup_missed_steps": total_warmup_steps,
        "total_active_true_steps": total_active_true_steps,
        "total_pred_steps_on_stepping": total_pred_steps_on_stepping,
        "full_session_step_mae": full_mae,
        "full_session_step_mape_pct": full_mape,
        "full_session_total_step_err_pct": full_total_err,
        "active_region_step_mae": active_mae,
        "active_region_step_mape_pct": active_mape,
        # Negative-class false alarms
        "false_step_rate_pct": round(false_step_rate_pct, 3),
        "false_steps_per_min": round(false_steps_per_min, 2),
        "stop_false_step_rate_pct": round(stop_false_rate_pct, 3),
        "confusion_matrix": cm,
        "num_eval_windows": int(len(y_act_true)),
    }


def composite_selection_score(metrics: Dict) -> float:
    """Balanced validation selection score prioritizing step counting + activity F1 - false alarms."""
    step_f1 = metrics["step_event_f1"] if metrics["step_event_f1"] is not None else 0.0
    active_mape = metrics["active_region_step_mape_pct"]
    mape_term = max(0.0, 1.0 - active_mape / 100.0) if active_mape is not None else 0.0
    return (
        0.45 * metrics["activity_macro_f1"]
        + 0.40 * step_f1
        + 0.15 * mape_term
        - 0.30 * (metrics["false_step_rate_pct"] / 100.0)
    )
