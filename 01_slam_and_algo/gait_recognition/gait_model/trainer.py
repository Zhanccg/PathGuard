"""Strictly leak-free 3-way (Train / Val / Blind-Test) LOSO cross-validation & deployment retraining."""

from dataclasses import dataclass
import math
import random
import time
from typing import Dict, List, Optional, Tuple
import numpy as np
import torch
from torch.utils.data import DataLoader

from .constants import NUM_CLASSES
from .dataset import AugmentationConfig, GaitWindowDataset
from .losses import MultiTaskGaitLoss
from .metrics import composite_selection_score, evaluate_predictions
from .models import count_parameters, create_model
from .preprocessing import WindowedDatasetArrays, compute_channel_stats


def set_global_seed(seed: int = 42) -> None:
    random.seed(seed)
    np.random.seed(seed)
    torch.manual_seed(seed)
    if torch.cuda.is_available():
        torch.cuda.manual_seed_all(seed)


@dataclass
class TrainConfig:
    arch: str = "v5_multiscale_bigru"
    epochs: int = 30
    batch_size: int = 64
    lr: float = 1.5e-3
    weight_decay: float = 1e-4
    label_smoothing: float = 0.05
    step_loss_weight: float = 1.8
    step_pos_weight: float = 3.5
    heatmap_loss_weight: float = 2.2
    heatmap_sigma: float = 1.5
    early_stop_patience: int = 8
    dropout: float = 0.25
    seed: int = 42
    tail_frames: int = 5
    stride_sec: float = 0.1
    step_prob_threshold: float = 0.50
    min_step_interval_sec: float = 0.26
    short_step_interval_sec: float = 0.21
    step_match_tolerance_ms: float = 150.0


def predict_on_indices(
    model: torch.nn.Module,
    arrays: WindowedDatasetArrays,
    indices: np.ndarray,
    mean: np.ndarray,
    std: np.ndarray,
    device: torch.device,
    batch_size: int = 128,
) -> Tuple[np.ndarray, np.ndarray]:
    """Run deterministic batched inference returning (pred_act[M], pred_step_prob[M])."""
    ds = GaitWindowDataset(arrays, indices, mean, std, augment_cfg=None)
    loader = DataLoader(ds, batch_size=batch_size, shuffle=False, num_workers=0)
    model.eval()
    act_preds: List[np.ndarray] = []
    step_probs: List[np.ndarray] = []
    with torch.no_grad():
        for xb, _, _, _ in loader:
            xb = xb.to(device, non_blocking=True)
            act_logits, step_logit, _ = model(xb)
            act_preds.append(torch.argmax(act_logits, dim=1).cpu().numpy())
            step_probs.append(torch.sigmoid(step_logit).cpu().numpy())
    return np.concatenate(act_preds), np.concatenate(step_probs)


def benchmark_single_window_latency(
    model: torch.nn.Module,
    window_len: int,
    device: torch.device,
    warmup: int = 20,
    iters: int = 200,
) -> Dict[str, float]:
    """Measure single-window real-time inference latency (P50 / P95 / P99 in ms)."""
    model.eval()
    dummy = torch.randn(1, 6, window_len, device=device)
    with torch.no_grad():
        for _ in range(warmup):
            _ = model(dummy)
        if device.type == "cuda":
            torch.cuda.synchronize()
        times_ms: List[float] = []
        for _ in range(iters):
            t0 = time.perf_counter()
            _ = model(dummy)
            if device.type == "cuda":
                torch.cuda.synchronize()
            times_ms.append((time.perf_counter() - t0) * 1000.0)
    arr = np.array(times_ms, dtype=np.float64)
    return {
        "latency_p50_ms": round(float(np.percentile(arr, 50)), 3),
        "latency_p95_ms": round(float(np.percentile(arr, 95)), 3),
        "latency_p99_ms": round(float(np.percentile(arr, 99)), 3),
    }


def make_loso_three_way_splits(subjects: List[str]) -> List[Tuple[List[str], Optional[str], str]]:
    """Build strictly disjoint (train_subjects, val_subject, blind_test_subject) tuples.

    With 4 subjects [S01, S02, S03, S04]:
      Fold 0: train=[S02, S03], val=S04, blind_test=S01
      Fold 1: train=[S03, S04], val=S01, blind_test=S02
      Fold 2: train=[S04, S01], val=S02, blind_test=S03
      Fold 3: train=[S01, S02], val=S03, blind_test=S04
    Guarantees the blind_test_subject NEVER touches normalization, early stopping, or checkpoint selection!
    """
    n = len(subjects)
    if n < 2:
        raise ValueError("LOSO cross-validation requires at least 2 distinct subjects.")
    splits: List[Tuple[List[str], Optional[str], str]] = []
    for i, test_s in enumerate(subjects):
        if n >= 3:
            val_s = subjects[(i - 1) % n]
            train_s = [s for s in subjects if s != test_s and s != val_s]
            splits.append((train_s, val_s, test_s))
        else:
            # Fallback when only 2 subjects exist: val will be carved from tail of train sessions
            train_s = [s for s in subjects if s != test_s]
            splits.append((train_s, None, test_s))
    return splits


def _carve_session_tail_val(
    arrays: WindowedDatasetArrays, pool_idx: np.ndarray, val_frac: float = 0.2
) -> Tuple[np.ndarray, np.ndarray]:
    """Temporal tail split per session with strict non-overlapping window guard.

    For any session split internally, guarantees:
      min(val_end_ts) - max(train_end_ts) >= window_duration_ms
    so ZERO raw IMU samples can ever overlap between train and val.
    Short sessions that cannot satisfy the guard gap are NEVER split internally; they are
    assigned atomically as whole sessions.
    """
    win_dur_ms = arrays.window_len * (1000.0 / arrays.target_hz)
    gap_windows = int(math.ceil(arrays.window_len / max(1, arrays.stride_len)))
    tr_parts: List[np.ndarray] = []
    va_parts: List[np.ndarray] = []
    short_sessions: List[np.ndarray] = []

    for sess in np.unique(arrays.session_ids[pool_idx]):
        s_idx = pool_idx[arrays.session_ids[pool_idx] == sess]
        s_idx = s_idx[np.argsort(arrays.end_timestamps_ms[s_idx])]
        n = len(s_idx)
        n_val = max(1, int(round(n * val_frac)))
        val_start = n - n_val
        split_pt = val_start - gap_windows
        if split_pt >= 1:
            train_max_ts = float(arrays.end_timestamps_ms[s_idx[split_pt - 1]])
            val_min_ts = float(arrays.end_timestamps_ms[s_idx[val_start]])
            if (val_min_ts - train_max_ts) >= (win_dur_ms - 1e-6):
                tr_parts.append(s_idx[:split_pt])
                va_parts.append(s_idx[val_start:])
                continue
        short_sessions.append(s_idx)

    if short_sessions:
        if va_parts:
            tr_parts.extend(short_sessions)
        elif len(short_sessions) >= 2:
            n_val_sess = max(1, min(len(short_sessions) - 1, int(round(len(short_sessions) * val_frac))))
            tr_parts.extend(short_sessions[:-n_val_sess])
            va_parts.extend(short_sessions[-n_val_sess:])
        else:
            raise ValueError(
                f"Cannot split single short session ({len(short_sessions[0])} windows) without raw-sample overlap; "
                f"need >= {gap_windows + 2} windows or >= 2 distinct sessions."
            )

    train_idx = np.concatenate(tr_parts)
    val_idx = np.concatenate(va_parts)
    assert len(np.intersect1d(train_idx, val_idx)) == 0, "Train/val index overlap detected!"

    shared = set(arrays.session_ids[train_idx].tolist()) & set(arrays.session_ids[val_idx].tolist())
    for sess in shared:
        tr_ts = arrays.end_timestamps_ms[train_idx[arrays.session_ids[train_idx] == sess]]
        va_ts = arrays.end_timestamps_ms[val_idx[arrays.session_ids[val_idx] == sess]]
        assert float(np.min(va_ts)) - float(np.max(tr_ts)) >= (win_dur_ms - 1e-6), (
            f"Temporal raw-sample overlap detected in session {sess}!"
        )
    return train_idx, val_idx


def train_one_split(
    arrays: WindowedDatasetArrays,
    train_idx: np.ndarray,
    val_idx: np.ndarray,
    train_cfg: TrainConfig,
    aug_cfg: Optional[AugmentationConfig],
    device: torch.device,
) -> Tuple[torch.nn.Module, np.ndarray, np.ndarray, Dict, List[Dict]]:
    """Train strictly on `train_idx`, select best epoch strictly on `val_idx` (NEVER sees blind test!)."""
    set_global_seed(train_cfg.seed)
    mean, std = compute_channel_stats(arrays.X[train_idx])

    train_ds = GaitWindowDataset(
        arrays, train_idx, mean, std,
        augment_cfg=aug_cfg,
        heatmap_sigma=train_cfg.heatmap_sigma,
        seed=train_cfg.seed,
    )
    train_loader = DataLoader(
        train_ds,
        batch_size=train_cfg.batch_size,
        shuffle=True,
        drop_last=len(train_ds) > train_cfg.batch_size,
        num_workers=0,
    )

    counts = np.bincount(arrays.y_activity[train_idx], minlength=NUM_CLASSES).astype(np.float32)
    weights = np.where(counts > 0, 1.0 / np.sqrt(np.maximum(counts, 1.0)), 1.0)
    weights = weights / np.mean(weights)
    class_weights = torch.tensor(weights, dtype=torch.float32, device=device)

    model = create_model(
        train_cfg.arch,
        in_channels=6,
        num_classes=NUM_CLASSES,
        tail_frames=train_cfg.tail_frames,
        dropout=train_cfg.dropout,
    ).to(device)
    criterion = MultiTaskGaitLoss(
        class_weights=class_weights,
        label_smoothing=train_cfg.label_smoothing,
        step_loss_weight=train_cfg.step_loss_weight,
        step_pos_weight=train_cfg.step_pos_weight,
        heatmap_loss_weight=train_cfg.heatmap_loss_weight,
    ).to(device)

    optimizer = torch.optim.AdamW(model.parameters(), lr=train_cfg.lr, weight_decay=train_cfg.weight_decay)
    scheduler = torch.optim.lr_scheduler.CosineAnnealingLR(optimizer, T_max=max(1, train_cfg.epochs), eta_min=1e-5)

    best_score = -1e9
    best_state = None
    best_val_metrics: Dict = {}
    history: List[Dict] = []
    no_improve = 0

    for epoch in range(1, train_cfg.epochs + 1):
        model.train()
        loss_sum = 0.0
        n_batches = 0
        for xb, ya, ys, yhm in train_loader:
            xb = xb.to(device, non_blocking=True)
            ya = ya.to(device, non_blocking=True)
            ys = ys.to(device, non_blocking=True)
            yhm = yhm.to(device, non_blocking=True)

            optimizer.zero_grad(set_to_none=True)
            act_logits, step_logit, hm_logits = model(xb)
            loss, _, _, _ = criterion(act_logits, step_logit, hm_logits, ya, ys, yhm)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), max_norm=3.0)
            optimizer.step()
            loss_sum += float(loss.item())
            n_batches += 1
        scheduler.step()

        pred_act, pred_step_prob = predict_on_indices(model, arrays, val_idx, mean, std, device)
        val_metrics = evaluate_predictions(
            arrays.y_activity[val_idx],
            pred_act,
            arrays.y_step_event[val_idx],
            pred_step_prob,
            arrays.session_ids[val_idx],
            arrays.end_timestamps_ms[val_idx],
            session_truth=arrays.session_truth,
            stride_sec=train_cfg.stride_sec,
            prob_threshold=train_cfg.step_prob_threshold,
            min_step_interval_sec=train_cfg.min_step_interval_sec,
            short_step_interval_sec=train_cfg.short_step_interval_sec,
            step_match_tolerance_ms=train_cfg.step_match_tolerance_ms,
        )
        score = composite_selection_score(val_metrics)
        history.append({
            "epoch": epoch,
            "train_loss": round(loss_sum / max(1, n_batches), 4),
            "val_macro_f1": val_metrics["activity_macro_f1"],
            "val_step_f1": val_metrics["step_event_f1"],
            "val_active_mape": val_metrics["active_region_step_mape_pct"],
            "val_false_step_pct": val_metrics["false_step_rate_pct"],
        })

        if score > best_score:
            best_score = score
            best_val_metrics = val_metrics
            best_state = {k: v.detach().cpu().clone() for k, v in model.state_dict().items()}
            no_improve = 0
        else:
            no_improve += 1
            if no_improve >= train_cfg.early_stop_patience:
                break

    if best_state is not None:
        model.load_state_dict(best_state)
    best_val_metrics["num_params"] = count_parameters(model)
    return model, mean, std, best_val_metrics, history


def run_loso_cross_validation(
    arrays: WindowedDatasetArrays,
    train_cfg: TrainConfig,
    aug_cfg: Optional[AugmentationConfig],
    device: torch.device,
) -> Tuple[Dict, List[Dict], Tuple[np.ndarray, np.ndarray]]:
    """Run strictly zero-leakage 3-way (Train / Val / Blind-Test) LOSO cross-validation.

    IMPORTANT:
      - In every fold, `test_subj` is 100% blind (NEVER used for mean/std, early stopping, or
        checkpoint selection).
      - Does NOT return a cherry-picked best fold model for export! Use
        `train_final_deployment_model()` after model selection to build the deployment weights.
    """
    subjects = sorted(np.unique(arrays.subject_ids).tolist())
    splits = make_loso_three_way_splits(subjects)

    all_act_true, all_act_pred = [], []
    all_step_true, all_step_prob = [], []
    all_sess, all_ts = [], []
    per_fold: List[Dict] = []
    sample_model_for_latency = None

    for fold_idx, (train_subjs, val_subj, test_subj) in enumerate(splits):
        test_idx = np.where(arrays.subject_ids == test_subj)[0]
        if val_subj is not None:
            val_idx = np.where(arrays.subject_ids == val_subj)[0]
            train_idx = np.where(np.isin(arrays.subject_ids, train_subjs))[0]
        else:
            pool_idx = np.where(arrays.subject_ids != test_subj)[0]
            train_idx, val_idx = _carve_session_tail_val(arrays, pool_idx, val_frac=0.20)

        # Hard runtime assertion: zero overlap between train, val, and blind test!
        assert len(np.intersect1d(train_idx, test_idx)) == 0
        assert len(np.intersect1d(val_idx, test_idx)) == 0
        assert len(np.intersect1d(train_idx, val_idx)) == 0

        fold_cfg = TrainConfig(**{**train_cfg.__dict__, "seed": train_cfg.seed + fold_idx})
        model, mean, std, _, _ = train_one_split(arrays, train_idx, val_idx, fold_cfg, aug_cfg, device)

        # Single-shot blind evaluation on held-out test_subj
        pred_act, pred_step_prob = predict_on_indices(model, arrays, test_idx, mean, std, device)
        fold_test_metrics = evaluate_predictions(
            arrays.y_activity[test_idx],
            pred_act,
            arrays.y_step_event[test_idx],
            pred_step_prob,
            arrays.session_ids[test_idx],
            arrays.end_timestamps_ms[test_idx],
            session_truth=arrays.session_truth,
            stride_sec=train_cfg.stride_sec,
            prob_threshold=train_cfg.step_prob_threshold,
            min_step_interval_sec=train_cfg.min_step_interval_sec,
            short_step_interval_sec=train_cfg.short_step_interval_sec,
            step_match_tolerance_ms=train_cfg.step_match_tolerance_ms,
        )
        fold_test_metrics["train_subjects"] = train_subjs
        fold_test_metrics["val_subject"] = val_subj or "session_tail_20pct"
        fold_test_metrics["test_subject"] = str(test_subj)
        per_fold.append(fold_test_metrics)

        all_act_true.append(arrays.y_activity[test_idx])
        all_act_pred.append(pred_act)
        all_step_true.append(arrays.y_step_event[test_idx])
        all_step_prob.append(pred_step_prob)
        all_sess.append(arrays.session_ids[test_idx])
        all_ts.append(arrays.end_timestamps_ms[test_idx])
        sample_model_for_latency = model

    y_act_all = np.concatenate(all_act_true)
    y_pred_all = np.concatenate(all_act_pred)
    y_step_all = np.concatenate(all_step_true)
    y_prob_all = np.concatenate(all_step_prob)
    sess_all = np.concatenate(all_sess)
    ts_all = np.concatenate(all_ts)

    agg = evaluate_predictions(
        y_act_all,
        y_pred_all,
        y_step_all,
        y_prob_all,
        sess_all,
        ts_all,
        session_truth=arrays.session_truth,
        stride_sec=train_cfg.stride_sec,
        prob_threshold=train_cfg.step_prob_threshold,
        min_step_interval_sec=train_cfg.min_step_interval_sec,
        short_step_interval_sec=train_cfg.short_step_interval_sec,
        step_match_tolerance_ms=train_cfg.step_match_tolerance_ms,
    )
    assert sample_model_for_latency is not None
    agg["num_params"] = count_parameters(sample_model_for_latency)
    agg["fold_macro_f1_std"] = round(float(np.std([f["activity_macro_f1"] for f in per_fold])), 4)
    agg["eval_protocol"] = "strict_3way_loso_blind_test"

    lat_cpu = benchmark_single_window_latency(
        sample_model_for_latency.to(torch.device("cpu")), arrays.X.shape[1], torch.device("cpu")
    )
    agg.update({f"cpu_{k}": v for k, v in lat_cpu.items()})
    if device.type == "cuda":
        sample_model_for_latency.to(device)
        lat_gpu = benchmark_single_window_latency(sample_model_for_latency, arrays.X.shape[1], device)
        agg.update({f"gpu_{k}": v for k, v in lat_gpu.items()})

    return agg, per_fold, (y_act_all, y_pred_all)


def train_final_deployment_model(
    arrays: WindowedDatasetArrays,
    train_cfg: TrainConfig,
    aug_cfg: Optional[AugmentationConfig],
    device: torch.device,
    holdout_subject: Optional[str] = None,
) -> Tuple[torch.nn.Module, np.ndarray, np.ndarray, Dict]:
    """Retrain final deployment weights on all training subjects (not a cherry-picked LOSO fold).

    If `holdout_subject` is provided, that subject is completely excluded from deployment training
    and evaluated once as an independent final acceptance test; otherwise a guarded temporal tail
    split across all subjects provides early-stopping validation so all subjects' patterns are learned.
    """
    all_idx = np.arange(len(arrays.y_activity))
    if holdout_subject is not None:
        pool_idx = np.where(arrays.subject_ids != holdout_subject)[0]
        accept_idx = np.where(arrays.subject_ids == holdout_subject)[0]
    else:
        pool_idx = all_idx
        accept_idx = np.array([], dtype=np.int64)

    train_idx, val_idx = _carve_session_tail_val(arrays, pool_idx, val_frac=0.15)
    model, mean, std, val_metrics, _ = train_one_split(
        arrays, train_idx, val_idx, train_cfg, aug_cfg, device
    )

    info: Dict = {
        "deployment_train_subjects": sorted(np.unique(arrays.subject_ids[train_idx]).tolist()),
        "deployment_val_strategy": "guarded_session_tail_15pct",
        "deployment_holdout_subject": holdout_subject,
        "deployment_val_macro_f1": val_metrics["activity_macro_f1"],
        "deployment_val_step_f1": val_metrics["step_event_f1"],
    }
    if len(accept_idx) > 0:
        pred_act, pred_step_prob = predict_on_indices(model, arrays, accept_idx, mean, std, device)
        acc_m = evaluate_predictions(
            arrays.y_activity[accept_idx],
            pred_act,
            arrays.y_step_event[accept_idx],
            pred_step_prob,
            arrays.session_ids[accept_idx],
            arrays.end_timestamps_ms[accept_idx],
            session_truth=arrays.session_truth,
            stride_sec=train_cfg.stride_sec,
            prob_threshold=train_cfg.step_prob_threshold,
            min_step_interval_sec=train_cfg.min_step_interval_sec,
            short_step_interval_sec=train_cfg.short_step_interval_sec,
            step_match_tolerance_ms=train_cfg.step_match_tolerance_ms,
        )
        info["independent_acceptance_metrics"] = {
            "activity_macro_f1": acc_m["activity_macro_f1"],
            "step_event_f1": acc_m["step_event_f1"],
            "full_session_step_mape_pct": acc_m["full_session_step_mape_pct"],
            "active_region_step_mape_pct": acc_m["active_region_step_mape_pct"],
            "false_step_rate_pct": acc_m["false_step_rate_pct"],
        }

    return model, mean, std, info
