"""Export trained scikit-learn binary gait models (LogisticRegression or Shallow RandomForest)
into a standalone, zero-dependency 16-feature C header (`gait_binary_model.h`) for Hi3861 MCU deployment,
plus a GCC parity test (`test_c_parity.c` + `parity_vectors.h`).
"""

from __future__ import annotations

from pathlib import Path
from typing import List, Optional
import numpy as np

from features import (
    FEATURE_NAMES,
    GAIT_DFT_KS,
    NUM_FEATURES,
    WIN_SIZE,
    build_dft_tables,
)


def _fmt_float_array(arr: np.ndarray, per_line: int = 10) -> str:
    vals = [f"{float(v):.7f}f" for v in arr.ravel()]
    lines = []
    for i in range(0, len(vals), per_line):
        lines.append("    " + ", ".join(vals[i : i + per_line]))
    return ",\n".join(lines)


def _generate_feature_extractor_c() -> str:
    cos_tbl, sin_tbl = build_dft_tables(WIN_SIZE)
    cos_rows = ",\n".join(
        "  {\n" + _fmt_float_array(cos_tbl[k], per_line=10) + "\n  }"
        for k in range(len(GAIT_DFT_KS))
    )
    sin_rows = ",\n".join(
        "  {\n" + _fmt_float_array(sin_tbl[k], per_line=10) + "\n  }"
        for k in range(len(GAIT_DFT_KS))
    )

    return f"""/* Precomputed DFT cos/sin tables for k=1,2,3 Hz (W={WIN_SIZE} @ 50Hz) -> zero trig calls at runtime */
static const float GAIT_DFT_COS[{len(GAIT_DFT_KS)}][GAIT_WIN_SIZE] = {{
{cos_rows}
}};

static const float GAIT_DFT_SIN[{len(GAIT_DFT_KS)}][GAIT_WIN_SIZE] = {{
{sin_rows}
}};

static inline float gait_fabsf(float x) {{
    return (x < 0.0f) ? -x : x;
}}

/* Zero-dependency IEEE-754 float32 sqrt (avoids missing sqrtf in bare-metal Hi3861 -lm_flash) */
static inline float gait_sqrtf(float x) {{
    if (x <= 0.0f) return 0.0f;
    union {{ float f; uint32_t u; }} v;
    v.f = x;
    v.u = (v.u >> 1) + 0x1FC00000U;
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
}}

static inline float gait_axis_std(const float *arr, int n) {{
    float inv_n = 1.0f / (float)n;
    float sum = 0.0f;
    for (int i = 0; i < n; ++i) sum += arr[i];
    float mean = sum * inv_n;
    float sq = 0.0f;
    for (int i = 0; i < n; ++i) {{
        float d = arr[i] - mean;
        sq += d * d;
    }}
    return gait_sqrtf(sq * inv_n);
}}

static inline float gait_axis_ptp(const float *arr, int n) {{
    float lo = 1e9f;
    float hi = -1e9f;
    for (int i = 0; i < n; ++i) {{
        if (arr[i] < lo) lo = arr[i];
        if (arr[i] > hi) hi = arr[i];
    }}
    return hi - lo;
}}

/**
 * @brief Extract 16 C-identical gait features from a 50-frame (1.0s @ 50Hz) window.
 */
static inline void gait_extract_features_50hz(
    const float ax[GAIT_WIN_SIZE],
    const float ay[GAIT_WIN_SIZE],
    const float az[GAIT_WIN_SIZE],
    const float gz[GAIT_WIN_SIZE],
    const float roll[GAIT_WIN_SIZE],
    const float pitch[GAIT_WIN_SIZE],
    float out_feat[GAIT_NUM_FEATURES]
) {{
    const int n = GAIT_WIN_SIZE;
    const float inv_n = 1.0f / (float)n;
    float amag[GAIT_WIN_SIZE];
    float d[GAIT_WIN_SIZE];

    float amag_sum = 0.0f;
    float amag_min = 1e9f;
    float amag_max = -1e9f;
    for (int i = 0; i < n; ++i) {{
        float m = gait_sqrtf(ax[i] * ax[i] + ay[i] * ay[i] + az[i] * az[i]);
        amag[i] = m;
        amag_sum += m;
        if (m < amag_min) amag_min = m;
        if (m > amag_max) amag_max = m;
    }}
    float amag_mean = amag_sum * inv_n;
    float amag_ptp = amag_max - amag_min;

    float total_ac_energy = 0.0f;
    float amag_abs_sum = 0.0f;
    float m4_sum = 0.0f;
    for (int i = 0; i < n; ++i) {{
        float di = amag[i] - amag_mean;
        float d2 = di * di;
        d[i] = di;
        total_ac_energy += d2;
        m4_sum += d2 * d2;
        amag_abs_sum += gait_fabsf(di);
    }}
    float var = total_ac_energy * inv_n;
    float amag_std = gait_sqrtf(var);
    float amag_mad = amag_abs_sum * inv_n;

    float amag_kurt = 3.0f;
    if (var > 1e-6f) {{
        amag_kurt = (m4_sum * inv_n) / (var * var + 1e-8f);
        if (amag_kurt > 30.0f) amag_kurt = 30.0f;
    }}

    int zcr_cnt = 0;
    float diff_sum = 0.0f;
    for (int i = 1; i < n; ++i) {{
        if ((d[i - 1] >= 0.0f && d[i] < 0.0f) || (d[i - 1] < 0.0f && d[i] >= 0.0f)) {{
            zcr_cnt++;
        }}
        diff_sum += gait_fabsf(amag[i] - amag[i - 1]);
    }}
    float amag_zcr = (float)zcr_cnt / (float)(n - 1);
    float amag_diff_mean = diff_sum / (float)(n - 1);

    float gait_power = 0.0f;
    for (int k = 0; k < {len(GAIT_DFT_KS)}; ++k) {{
        float re = 0.0f;
        float im = 0.0f;
        for (int i = 0; i < n; ++i) {{
            re += d[i] * GAIT_DFT_COS[k][i];
            im += d[i] * GAIT_DFT_SIN[k][i];
        }}
        gait_power += 2.0f * inv_n * (re * re + im * im);
    }}
    float amag_gait_ratio = gait_power / (total_ac_energy + 1e-6f);
    if (amag_gait_ratio > 1.0f) amag_gait_ratio = 1.0f;
    float amag_gait_amp = gait_sqrtf(gait_power > 0.0f ? (gait_power * inv_n) : 0.0f);

    float acc_xyz_std_sum = gait_axis_std(ax, n) + gait_axis_std(ay, n) + gait_axis_std(az, n);
    float amag_to_xyz_ratio = amag_std / (acc_xyz_std_sum + 1e-4f);

    float gz_abs_sum = 0.0f;
    float gz_max_abs = 0.0f;
    for (int i = 0; i < n; ++i) {{
        float ga = gait_fabsf(gz[i]);
        gz_abs_sum += ga;
        if (ga > gz_max_abs) gz_max_abs = ga;
    }}
    float gz_abs_mean = gz_abs_sum * inv_n;
    float gz_std = gait_axis_std(gz, n);

    float roll_std = gait_axis_std(roll, n);
    float pitch_std = gait_axis_std(pitch, n);
    float rp_ptp = gait_axis_ptp(roll, n) + gait_axis_ptp(pitch, n);

    out_feat[0]  = amag_std;
    out_feat[1]  = amag_ptp;
    out_feat[2]  = amag_mad;
    out_feat[3]  = amag_zcr;
    out_feat[4]  = amag_diff_mean;
    out_feat[5]  = amag_gait_ratio;
    out_feat[6]  = amag_gait_amp;
    out_feat[7]  = acc_xyz_std_sum;
    out_feat[8]  = amag_to_xyz_ratio;
    out_feat[9]  = gz_abs_mean;
    out_feat[10] = gz_std;
    out_feat[11] = gz_max_abs;
    out_feat[12] = roll_std;
    out_feat[13] = pitch_std;
    out_feat[14] = rp_ptp;
    out_feat[15] = amag_kurt;
}}
"""


def _generate_logreg_c(pipeline, threshold: float, deadzone_std: float) -> str:
    scaler = pipeline.named_steps["scaler"]
    clf = pipeline.named_steps["clf"]
    mean = scaler.mean_.astype(np.float32)
    scale = scaler.scale_.astype(np.float32)
    weights = clf.coef_[0].astype(np.float32)
    bias = float(clf.intercept_[0])

    return f"""/* Model type: StandardScaler + LogisticRegression (Flash < 2.2 KB) */
#define GAIT_MODEL_NAME          "logreg"
#define GAIT_DEFAULT_THRESHOLD   {threshold:.4f}f
#define GAIT_DEADZONE_AMAG_STD   {deadzone_std:.4f}f

static const float GAIT_SCALER_MEAN[GAIT_NUM_FEATURES] = {{
{_fmt_float_array(mean, per_line=8)}
}};

static const float GAIT_SCALER_SCALE[GAIT_NUM_FEATURES] = {{
{_fmt_float_array(scale, per_line=8)}
}};

static const float GAIT_LR_WEIGHTS[GAIT_NUM_FEATURES] = {{
{_fmt_float_array(weights, per_line=8)}
}};

static const float GAIT_LR_BIAS = {bias:.7f}f;

static inline float gait_predict_proba(const float feat[GAIT_NUM_FEATURES]) {{
    float z = GAIT_LR_BIAS;
    for (int i = 0; i < GAIT_NUM_FEATURES; ++i) {{
        float x_norm = (feat[i] - GAIT_SCALER_MEAN[i]) / GAIT_SCALER_SCALE[i];
        z += GAIT_LR_WEIGHTS[i] * x_norm;
    }}
    if (z > 20.0f) return 1.0f;
    if (z < -20.0f) return 0.0f;
    return 1.0f / (1.0f + expf(-z));
}}
"""


def _tree_to_c_lines(tree, node_id: int, indent: int) -> List[str]:
    pad = "    " * indent
    left = int(tree.children_left[node_id])
    right = int(tree.children_right[node_id])
    if left == -1 and right == -1:
        counts = tree.value[node_id][0]
        total = float(np.sum(counts))
        prob_pos = float(counts[1] / total) if total > 0.0 else 0.0
        return [f"{pad}return {prob_pos:.7f}f;"]

    feat_idx = int(tree.feature[node_id])
    thresh = float(tree.threshold[node_id])
    lines = [f"{pad}if (feat[{feat_idx}] <= {thresh:.7f}f) {{"]
    lines.extend(_tree_to_c_lines(tree, left, indent + 1))
    lines.append(f"{pad}}} else {{")
    lines.extend(_tree_to_c_lines(tree, right, indent + 1))
    lines.append(f"{pad}}}")
    return lines


def _generate_rf_c(rf_model, threshold: float, deadzone_std: float) -> str:
    estimators = rf_model.estimators_
    n_trees = len(estimators)
    tree_funcs: List[str] = []
    calls: List[str] = []

    for idx, est in enumerate(estimators):
        body = "\n".join(_tree_to_c_lines(est.tree_, 0, indent=1))
        tree_funcs.append(
            f"static inline float gait_rf_tree_{idx}(const float feat[GAIT_NUM_FEATURES]) {{\n{body}\n}}"
        )
        calls.append(f"    prob_sum += gait_rf_tree_{idx}(feat);")

    funcs_str = "\n\n".join(tree_funcs)
    calls_str = "\n".join(calls)
    return f"""/* Model type: Shallow RandomForest ({n_trees} trees, zero scaler/expf needed) */
#define GAIT_MODEL_NAME          "shallow_rf"
#define GAIT_DEFAULT_THRESHOLD   {threshold:.4f}f
#define GAIT_DEADZONE_AMAG_STD   {deadzone_std:.4f}f

{funcs_str}

static inline float gait_predict_proba(const float feat[GAIT_NUM_FEATURES]) {{
    float prob_sum = 0.0f;
{calls_str}
    return prob_sum / {float(n_trees):.1f}f;
}}
"""


def export_model_to_hi3861_header(
    model_type: str,
    model_obj,
    threshold: float,
    out_header_path: Path,
    deadzone_std: float = 0.025,
    vote_k: int = 3,
    peak_min_height_g: float = 1.10,
    peak_min_span_g: float = 0.12,
    min_step_interval_ms: int = 320,
    startup_recover_ms: int = 650,
    sample_raw_windows: Optional[np.ndarray] = None,
    sample_expected_probs: Optional[np.ndarray] = None,
) -> dict:
    """Write `gait_binary_model.h` and optional GCC parity test files next to it."""
    out_header_path = Path(out_header_path)
    out_header_path.parent.mkdir(parents=True, exist_ok=True)

    feat_comment = "\n".join(f" *   [{i:2d}] {name}" for i, name in enumerate(FEATURE_NAMES))
    extractor_c = _generate_feature_extractor_c()

    if model_type == "logreg":
        model_c = _generate_logreg_c(model_obj, threshold, deadzone_std)
        math_include = "#include <math.h>\n"
    elif model_type == "shallow_rf":
        model_c = _generate_rf_c(model_obj, threshold, deadzone_std)
        math_include = ""
    else:
        raise ValueError(f"Unsupported Hi3861 export model_type: {model_type}")

    header_text = f"""/**
 * @file gait_binary_model.h
 * @brief Auto-generated Hi3861 on-board binary gait classifier (FORWARD=1 vs STATIC=0).
 *
 * Feature layout (16 float32 values from 50-frame 1.0s @ 50Hz window):
{feat_comment}
 *
 * Unified deployment parameters (synced with deploy_config.json):
 *   threshold={threshold:.4f}, deadzone_std={deadzone_std:.4f}, vote_k={vote_k},
 *   peak_min_height_g={peak_min_height_g:.2f}, peak_min_span_g={peak_min_span_g:.2f},
 *   min_step_interval_ms={min_step_interval_ms}, startup_recover_ms={startup_recover_ms}
 *
 * Integration in cane_main_app.c:
 *   Call gait_tracker_push_50hz(&s_gait_tracker, ax, ay, az, gz, roll, pitch, now_ms)
 *   and append "mv","mvp","steps","step_ts","step_span" to UDP :8888 JSON.
 */

#ifndef PATHGUARD_GAIT_BINARY_MODEL_H
#define PATHGUARD_GAIT_BINARY_MODEL_H

{math_include}#include <stdint.h>

#ifdef __cplusplus
extern "C" {{
#endif

#define GAIT_WIN_SIZE      {WIN_SIZE}
#define GAIT_NUM_FEATURES  {NUM_FEATURES}

{extractor_c}

{model_c}

/**
 * @brief End-to-end 50Hz window inference with small-amplitude static deadzone.
 * @param out_prob   Optional output pointer for P(FORWARD) in [0.0, 1.0].
 * @param threshold  Decision threshold (pass GAIT_DEFAULT_THRESHOLD by default).
 * @return 1 if FORWARD walking, 0 if STATIC (stop / in-place shake / in-place turn).
 */
static inline uint8_t gait_infer_window_50hz(
    const float ax[GAIT_WIN_SIZE],
    const float ay[GAIT_WIN_SIZE],
    const float az[GAIT_WIN_SIZE],
    const float gz[GAIT_WIN_SIZE],
    const float roll[GAIT_WIN_SIZE],
    const float pitch[GAIT_WIN_SIZE],
    float *out_prob,
    float threshold
) {{
    float feat[GAIT_NUM_FEATURES];
    gait_extract_features_50hz(ax, ay, az, gz, roll, pitch, feat);

    /* Hard low-amplitude deadzone: completely still -> prob = 0.0 without ambiguity */
    if (feat[0] < GAIT_DEADZONE_AMAG_STD) {{
        if (out_prob) *out_prob = 0.0f;
        return 0U;
    }}

    float prob = gait_predict_proba(feat);
    if (out_prob) *out_prob = prob;
    return (prob >= threshold) ? 1U : 0U;
}}

/* ==================== Streaming 50Hz Motion Gate + Anti-Shake Step Counter ==================== */
#define GAIT_TRACKER_STRIDE           10U                      /* 10 frames @ 50Hz = 0.2s inference update */
#define GAIT_TRACKER_VOTE_K           {int(vote_k)}U                       /* majority vote anti-jitter window */
#define GAIT_TRACKER_DEFAULT_THR      GAIT_DEFAULT_THRESHOLD   /* Unified with validation-selected threshold */
#define GAIT_PEAK_MIN_HEIGHT_G        {peak_min_height_g:.4f}f                  /* Foot-strike peak minimum |a| (g) */
#define GAIT_PEAK_MIN_SPAN_G          {peak_min_span_g:.4f}f                  /* Peak-to-valley prominence minimum (g) */
#define GAIT_MIN_STEP_INTERVAL_MS     {int(min_step_interval_ms)}U                     /* Physiological min interval between steps (ms) */
#define GAIT_STARTUP_RECOVER_MS       {int(startup_recover_ms)}U                     /* Recover 1st step when gate flips 0 -> 1 */

typedef struct {{
    float ax[GAIT_WIN_SIZE];
    float ay[GAIT_WIN_SIZE];
    float az[GAIT_WIN_SIZE];
    float gz[GAIT_WIN_SIZE];
    float roll[GAIT_WIN_SIZE];
    float pitch[GAIT_WIN_SIZE];
    uint16_t head;
    uint16_t count;
    uint16_t since_infer;

    float threshold;
    uint8_t votes[GAIT_TRACKER_VOTE_K];
    uint8_t vote_idx;
    uint8_t vote_cnt;

    /* Causal 3-point moving average & gated peak detector state */
    float a_hist[3];
    uint8_t a_hist_cnt;
    float sm_prev2;
    float sm_prev1;
    float valley_min;
    uint8_t has_last_step;
    uint32_t pending_peak_ms;
    float pending_peak_span_g;
    uint8_t has_pending_peak;

    /* Ungated legacy peak baseline & frame-gap detector (for frontend A/B comparison only) */
    float raw_valley_min;
    uint32_t raw_last_step_ms;
    uint8_t has_raw_last_step;
    uint32_t last_push_ms;
    uint8_t has_last_push;

    /* Public outputs ready to serialize into UDP JSON */
    uint8_t mv;                 /* 1 = FORWARD walking, 0 = STATIC (stop / shake / turn) */
    float mvp;                  /* Latest P(FORWARD) probability in [0.0, 1.0] */
    uint32_t total_steps;       /* Cumulative anti-shake forward step counter */
    uint32_t last_step_ms;      /* Valid foot-strike timestamp (boot ms, 0 if none yet) */
    float last_step_span_g;     /* Latest valid step peak-to-valley |a| span (g, for Weinberg) */
    uint32_t raw_steps;         /* Legacy ungated peak step counter (frontend A/B comparison) */
    float clean_a;              /* Causal 3-point smoothed |a| (g, frontend A/B comparison) */
    uint8_t gap_flag;           /* 0=normal (~20ms), 1=40ms single gap, 2=>40ms gap/timeout */
}} GaitStepTracker;

static inline void gait_tracker_init(GaitStepTracker *tr, float threshold) {{
    if (!tr) return;
    for (int i = 0; i < GAIT_WIN_SIZE; ++i) {{
        tr->ax[i] = 0.0f; tr->ay[i] = 0.0f; tr->az[i] = 1.0f;
        tr->gz[i] = 0.0f; tr->roll[i] = 0.0f; tr->pitch[i] = 0.0f;
    }}
    tr->head = 0U;
    tr->count = 0U;
    tr->since_infer = 0U;
    tr->threshold = (threshold > 0.05f && threshold < 0.99f) ? threshold : GAIT_TRACKER_DEFAULT_THR;
    for (uint8_t i = 0; i < GAIT_TRACKER_VOTE_K; ++i) tr->votes[i] = 0U;
    tr->vote_idx = 0U;
    tr->vote_cnt = 0U;

    tr->a_hist[0] = 1.0f; tr->a_hist[1] = 1.0f; tr->a_hist[2] = 1.0f;
    tr->a_hist_cnt = 0U;
    tr->sm_prev2 = 1.0f;
    tr->sm_prev1 = 1.0f;
    tr->valley_min = 1.0f;
    tr->has_last_step = 0U;
    tr->pending_peak_ms = 0U;
    tr->pending_peak_span_g = 0.0f;
    tr->has_pending_peak = 0U;

    tr->raw_valley_min = 1.0f;
    tr->raw_last_step_ms = 0U;
    tr->has_raw_last_step = 0U;
    tr->last_push_ms = 0U;
    tr->has_last_push = 0U;

    tr->mv = 0U;
    tr->mvp = 0.0f;
    tr->total_steps = 0U;
    tr->last_step_ms = 0U;
    tr->last_step_span_g = 0.0f;
    tr->raw_steps = 0U;
    tr->clean_a = 1.0f;
    tr->gap_flag = 0U;
}}

/* Call on IMU timeout (has_imu==0): freezes mv/mvp cleanly while PRESERVING total_steps & last_step_* */
static inline void gait_tracker_on_timeout(GaitStepTracker *tr) {{
    if (!tr) return;
    tr->count = 0U;
    tr->since_infer = 0U;
    tr->vote_cnt = 0U;
    tr->a_hist_cnt = 0U;
    tr->has_pending_peak = 0U;
    tr->pending_peak_span_g = 0.0f;
    tr->has_last_push = 0U;
    tr->mv = 0U;
    tr->mvp = 0.0f;
    tr->gap_flag = 2U;
}}

/**
 * @brief Push one 50Hz JY61P sample; updates mv, mvp, total_steps, last_step_ms, last_step_span_g.
 * @return 1 if an inference window ran on this call (for exact hi_get_us() profiling), 0 otherwise.
 */
static inline uint8_t gait_tracker_push_50hz(
    GaitStepTracker *tr,
    float ax, float ay, float az,
    float gz, float roll, float pitch,
    uint32_t now_ms
) {{
    if (!tr) return 0U;
    uint8_t did_infer = 0U;

    /* 0. Track inter-frame gap status (0=normal ~20ms, 1=31..45ms single miss, 2=>45ms gap) */
    if (tr->has_last_push != 0U) {{
        const uint32_t dt_ms = now_ms - tr->last_push_ms;
        if (dt_ms > 45U) {{
            tr->gap_flag = 2U;
        }} else if (dt_ms > 30U) {{
            tr->gap_flag = 1U;
        }} else {{
            tr->gap_flag = 0U;
        }}
    }} else {{
        tr->gap_flag = 0U;
        tr->has_last_push = 1U;
    }}
    tr->last_push_ms = now_ms;

    /* 1. Push sample into 50-frame circular buffer */
    tr->ax[tr->head] = ax;
    tr->ay[tr->head] = ay;
    tr->az[tr->head] = az;
    tr->gz[tr->head] = gz;
    tr->roll[tr->head] = roll;
    tr->pitch[tr->head] = pitch;
    tr->head = (uint16_t)((tr->head + 1U) % GAIT_WIN_SIZE);
    if (tr->count < GAIT_WIN_SIZE) tr->count++;
    tr->since_infer++;

    /* 2. Run TinyML inference every 10 frames (0.2s) once 50 frames are full */
    if (tr->count >= GAIT_WIN_SIZE && tr->since_infer >= GAIT_TRACKER_STRIDE) {{
        tr->since_infer = 0U;
        did_infer = 1U;
        float w_ax[GAIT_WIN_SIZE], w_ay[GAIT_WIN_SIZE], w_az[GAIT_WIN_SIZE];
        float w_gz[GAIT_WIN_SIZE], w_r[GAIT_WIN_SIZE], w_p[GAIT_WIN_SIZE];
        for (uint16_t i = 0; i < GAIT_WIN_SIZE; ++i) {{
            uint16_t idx = (uint16_t)((tr->head + i) % GAIT_WIN_SIZE);
            w_ax[i] = tr->ax[idx]; w_ay[i] = tr->ay[idx]; w_az[i] = tr->az[idx];
            w_gz[i] = tr->gz[idx]; w_r[i]  = tr->roll[idx]; w_p[i] = tr->pitch[idx];
        }}
        float prob = 0.0f;
        uint8_t raw_mv = gait_infer_window_50hz(w_ax, w_ay, w_az, w_gz, w_r, w_p, &prob, tr->threshold);
        tr->mvp = prob;

        tr->votes[tr->vote_idx] = raw_mv;
        tr->vote_idx = (uint8_t)((tr->vote_idx + 1U) % GAIT_TRACKER_VOTE_K);
        if (tr->vote_cnt < GAIT_TRACKER_VOTE_K) tr->vote_cnt++;
        uint8_t ones = 0U;
        for (uint8_t i = 0; i < tr->vote_cnt; ++i) ones += tr->votes[i];

        uint8_t prev_mv = tr->mv;
        tr->mv = (uint8_t)((ones * 2U >= tr->vote_cnt) ? 1U : 0U);

        /* Startup 1st-step recovery when gate opens 0 -> 1 within GAIT_STARTUP_RECOVER_MS */
        if (prev_mv == 0U && tr->mv == 1U && tr->has_pending_peak != 0U) {{
            if ((now_ms - tr->pending_peak_ms) <= GAIT_STARTUP_RECOVER_MS) {{
                if (tr->has_last_step == 0U ||
                    (tr->pending_peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS) {{
                    tr->total_steps++;
                    tr->last_step_ms = tr->pending_peak_ms;
                    tr->last_step_span_g = tr->pending_peak_span_g;
                    tr->has_last_step = 1U;
                }}
            }}
            tr->has_pending_peak = 0U;
            tr->pending_peak_span_g = 0.0f;
        }}
    }}

    /* 3. Causal 3-point smoothed |a| + ungated baseline & TinyML-gated peak detectors */
    float amag = gait_sqrtf(ax * ax + ay * ay + az * az);
    if (tr->a_hist_cnt == 0U) {{
        tr->a_hist[0] = amag; tr->a_hist[1] = amag; tr->a_hist[2] = amag;
        tr->a_hist_cnt = 1U;
        tr->sm_prev2 = amag;
        tr->sm_prev1 = amag;
        tr->valley_min = amag;
        tr->raw_valley_min = amag;
        tr->clean_a = amag;
        return did_infer;
    }}
    tr->a_hist[0] = tr->a_hist[1];
    tr->a_hist[1] = tr->a_hist[2];
    tr->a_hist[2] = amag;
    if (tr->a_hist_cnt < 3U) tr->a_hist_cnt++;
    float sm_cur = (tr->a_hist[0] + tr->a_hist[1] + tr->a_hist[2]) * (1.0f / 3.0f);
    tr->clean_a = sm_cur;
    if (sm_cur < tr->valley_min) tr->valley_min = sm_cur;
    if (sm_cur < tr->raw_valley_min) tr->raw_valley_min = sm_cur;

    if (tr->a_hist_cnt >= 3U) {{
        uint8_t is_peak = (uint8_t)((tr->sm_prev1 > tr->sm_prev2) && (tr->sm_prev1 >= sm_cur));
        if (is_peak && tr->sm_prev1 >= GAIT_PEAK_MIN_HEIGHT_G) {{
            uint32_t peak_ms = (now_ms >= 20U) ? (now_ms - 20U) : now_ms;

            /* (A) Legacy ungated peak counter (for frontend Before-vs-After comparison only) */
            float raw_span = tr->sm_prev1 - tr->raw_valley_min;
            uint8_t raw_gap_ok = (uint8_t)(tr->has_raw_last_step == 0U ||
                                           (peak_ms - tr->raw_last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS);
            if (raw_span >= GAIT_PEAK_MIN_SPAN_G && raw_gap_ok) {{
                tr->raw_steps++;
                tr->raw_last_step_ms = peak_ms;
                tr->has_raw_last_step = 1U;
                tr->raw_valley_min = sm_cur;
            }}

            /* (B) TinyML-gated anti-shake peak counter (drives real navigation & localization) */
            float span = tr->sm_prev1 - tr->valley_min;
            uint8_t gap_ok = (uint8_t)(tr->has_last_step == 0U ||
                                       (peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS);
            if (span >= GAIT_PEAK_MIN_SPAN_G && gap_ok) {{
                if (tr->mv == 1U) {{
                    tr->total_steps++;
                    tr->last_step_ms = peak_ms;
                    tr->last_step_span_g = span;
                    tr->has_last_step = 1U;
                    tr->has_pending_peak = 0U;
                    tr->pending_peak_span_g = 0.0f;
                }} else {{
                    tr->pending_peak_ms = peak_ms;
                    tr->pending_peak_span_g = span;
                    tr->has_pending_peak = 1U;
                }}
                tr->valley_min = sm_cur;
            }}
        }}
    }}

    if (tr->has_pending_peak != 0U && (now_ms - tr->pending_peak_ms) > GAIT_STARTUP_RECOVER_MS) {{
        tr->has_pending_peak = 0U;
        tr->pending_peak_span_g = 0.0f;
    }}

    tr->sm_prev2 = tr->sm_prev1;
    tr->sm_prev1 = sm_cur;
    return did_infer;
}}

#ifdef __cplusplus
}}
#endif

#endif /* PATHGUARD_GAIT_BINARY_MODEL_H */
"""
    out_header_path.write_text(header_text, encoding="utf-8")

    if model_type == "logreg":
        est_flash_kb = round(2.1, 2)
    else:
        total_nodes = sum(int(e.tree_.node_count) for e in model_obj.estimators_)
        est_flash_kb = round(1.8 + total_nodes * 0.028, 2)

    parity_c_path = None
    if sample_raw_windows is not None and sample_expected_probs is not None and len(sample_raw_windows) > 0:
        k = min(20, len(sample_raw_windows))
        vec_blocks = []
        for idx in range(k):
            w = sample_raw_windows[idx]
            p = float(sample_expected_probs[idx])
            vec_blocks.append(
                "  {\n"
                f"    {{ {_fmt_float_array(w[0], 10).strip()} }},\n"
                f"    {{ {_fmt_float_array(w[1], 10).strip()} }},\n"
                f"    {{ {_fmt_float_array(w[2], 10).strip()} }},\n"
                f"    {{ {_fmt_float_array(w[3], 10).strip()} }},\n"
                f"    {{ {_fmt_float_array(w[4], 10).strip()} }},\n"
                f"    {{ {_fmt_float_array(w[5], 10).strip()} }},\n"
                f"    {p:.7f}f\n"
                "  }"
            )
        vectors_h = out_header_path.parent / "parity_vectors.h"
        vectors_h.write_text(
            "#ifndef PARITY_VECTORS_H\n#define PARITY_VECTORS_H\n\n"
            f"#define NUM_PARITY_SAMPLES {k}\n\n"
            "typedef struct {\n"
            f"    float ax[{WIN_SIZE}];\n"
            f"    float ay[{WIN_SIZE}];\n"
            f"    float az[{WIN_SIZE}];\n"
            f"    float gz[{WIN_SIZE}];\n"
            f"    float roll[{WIN_SIZE}];\n"
            f"    float pitch[{WIN_SIZE}];\n"
            "    float expected_prob;\n"
            "} ParitySample;\n\n"
            "static const ParitySample PARITY_SAMPLES[NUM_PARITY_SAMPLES] = {\n"
            + ",\n".join(vec_blocks)
            + "\n};\n\n#endif\n",
            encoding="utf-8",
        )

        parity_c_path = out_header_path.parent / "test_c_parity.c"
        parity_c_path.write_text(
            """/* Compile & run in Ubuntu VM or Docker:
 *   gcc -O2 -Wall -Wextra -Werror -I../../include test_c_parity.c -lm -o test_c_parity && ./test_c_parity
 */
#include <math.h>
#include <stdio.h>
#include "gait_binary_model.h"
#include "parity_vectors.h"

int main(void) {
    float max_err = 0.0f;
    int mismatch_cls = 0;
    for (int i = 0; i < NUM_PARITY_SAMPLES; ++i) {
        float feat[GAIT_NUM_FEATURES];
        gait_extract_features_50hz(
            PARITY_SAMPLES[i].ax, PARITY_SAMPLES[i].ay,
            PARITY_SAMPLES[i].az, PARITY_SAMPLES[i].gz,
            PARITY_SAMPLES[i].roll, PARITY_SAMPLES[i].pitch, feat
        );
        float c_prob = gait_predict_proba(feat);
        float py_prob = PARITY_SAMPLES[i].expected_prob;
        float err = fabsf(c_prob - py_prob);
        if (err > max_err) max_err = err;
        int c_cls = (c_prob >= GAIT_DEFAULT_THRESHOLD) ? 1 : 0;
        int py_cls = (py_prob >= GAIT_DEFAULT_THRESHOLD) ? 1 : 0;
        if (c_cls != py_cls) mismatch_cls++;
        printf("[%02d] py=%.5f  c=%.5f  diff=%.6f  cls=%d\\n", i, py_prob, c_prob, err, c_cls);
    }
    printf("\\nModel=%s  Thr=%.4f  MaxProbDiff=%.6f  ClassMismatches=%d/%d\\n",
           GAIT_MODEL_NAME, (double)GAIT_DEFAULT_THRESHOLD, (double)max_err, mismatch_cls, NUM_PARITY_SAMPLES);

    /* Also exercise GaitStepTracker streaming API (including step_ts & step_span) */
    static GaitStepTracker tr;
    gait_tracker_init(&tr, GAIT_TRACKER_DEFAULT_THR);
    unsigned int infer_calls = 0U;
    for (int i = 0; i < GAIT_WIN_SIZE; ++i) {
        infer_calls += (unsigned int)gait_tracker_push_50hz(
            &tr,
            PARITY_SAMPLES[0].ax[i], PARITY_SAMPLES[0].ay[i], PARITY_SAMPLES[0].az[i],
            PARITY_SAMPLES[0].gz[i], PARITY_SAMPLES[0].roll[i], PARITY_SAMPLES[0].pitch[i],
            (uint32_t)(i * 20)
        );
    }
    printf("Tracker smoke: sizeof=%u B  infer_calls=%u  mv=%u  mvp=%.4f  steps=%u  step_ts=%u  step_span=%.3f  raw_steps=%u  clean_a=%.3f  gap_flag=%u\\n",
           (unsigned int)sizeof(GaitStepTracker), infer_calls,
           (unsigned int)tr.mv, (double)tr.mvp, (unsigned int)tr.total_steps,
           (unsigned int)tr.last_step_ms, (double)tr.last_step_span_g,
           (unsigned int)tr.raw_steps, (double)tr.clean_a, (unsigned int)tr.gap_flag);
    gait_tracker_on_timeout(&tr);

    if (max_err < 1e-3f && mismatch_cls == 0) {
        printf("PARITY CHECK PASSED! Ready to compile into Hi3861.\\n");
        return 0;
    }
    printf("PARITY CHECK FAILED!\\n");
    return 1;
}
""",
            encoding="utf-8",
        )

    return {
        "header_path": str(out_header_path),
        "parity_c_path": str(parity_c_path) if parity_c_path else None,
        "model_type": model_type,
        "threshold": round(float(threshold), 4),
        "est_flash_kb": est_flash_kb,
        "est_ram_kb": 1.32,
    }
