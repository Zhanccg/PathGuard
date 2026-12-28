/**
 * @file gait_binary_model.h
 * @brief Auto-generated Hi3861 on-board binary gait classifier (FORWARD=1 vs STATIC=0).
 *
 * Feature layout (16 float32 values from 50-frame 1.0s @ 50Hz window):
 *   [ 0] amag_std
 *   [ 1] amag_ptp
 *   [ 2] amag_mad
 *   [ 3] amag_zcr
 *   [ 4] amag_diff_mean
 *   [ 5] amag_gait_ratio
 *   [ 6] amag_gait_amp
 *   [ 7] acc_xyz_std_sum
 *   [ 8] amag_to_xyz_ratio
 *   [ 9] gz_abs_mean
 *   [10] gz_std
 *   [11] gz_max_abs
 *   [12] roll_std
 *   [13] pitch_std
 *   [14] rp_ptp
 *   [15] amag_kurt
 *
 * Integration tip in cane_main_app.c:
 *   Maintain 50-sample ring buffers for ax, ay, az, gz, roll, pitch; every 10 frames (0.2s),
 *   call gait_infer_window_50hz(...) and attach "mv":%u,"mvp":%.2f to UDP JSON.
 */

#ifndef PATHGUARD_GAIT_BINARY_MODEL_H
#define PATHGUARD_GAIT_BINARY_MODEL_H

#include <math.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GAIT_WIN_SIZE      50
#define GAIT_NUM_FEATURES  16

/* Precomputed DFT cos/sin tables for k=1,2,3 Hz (W=50 @ 50Hz) -> zero trig calls at runtime */
static const float GAIT_DFT_COS[3][GAIT_WIN_SIZE] = {
  {
    1.0000000f, 0.9921147f, 0.9685832f, 0.9297765f, 0.8763067f, 0.8090170f, 0.7289686f, 0.6374240f, 0.5358268f, 0.4257793f,
    0.3090170f, 0.1873813f, 0.0627905f, -0.0627905f, -0.1873813f, -0.3090170f, -0.4257793f, -0.5358268f, -0.6374240f, -0.7289686f,
    -0.8090170f, -0.8763067f, -0.9297765f, -0.9685832f, -0.9921147f, -1.0000000f, -0.9921147f, -0.9685832f, -0.9297765f, -0.8763067f,
    -0.8090170f, -0.7289686f, -0.6374240f, -0.5358268f, -0.4257793f, -0.3090170f, -0.1873813f, -0.0627905f, 0.0627905f, 0.1873813f,
    0.3090170f, 0.4257793f, 0.5358268f, 0.6374240f, 0.7289686f, 0.8090170f, 0.8763067f, 0.9297765f, 0.9685832f, 0.9921147f
  },
  {
    1.0000000f, 0.9685832f, 0.8763067f, 0.7289686f, 0.5358268f, 0.3090170f, 0.0627905f, -0.1873813f, -0.4257793f, -0.6374240f,
    -0.8090170f, -0.9297765f, -0.9921147f, -0.9921147f, -0.9297765f, -0.8090170f, -0.6374240f, -0.4257793f, -0.1873813f, 0.0627905f,
    0.3090170f, 0.5358268f, 0.7289686f, 0.8763067f, 0.9685832f, 1.0000000f, 0.9685832f, 0.8763067f, 0.7289686f, 0.5358268f,
    0.3090170f, 0.0627905f, -0.1873813f, -0.4257793f, -0.6374240f, -0.8090170f, -0.9297765f, -0.9921147f, -0.9921147f, -0.9297765f,
    -0.8090170f, -0.6374240f, -0.4257793f, -0.1873813f, 0.0627905f, 0.3090170f, 0.5358268f, 0.7289686f, 0.8763067f, 0.9685832f
  },
  {
    1.0000000f, 0.9297765f, 0.7289686f, 0.4257793f, 0.0627905f, -0.3090170f, -0.6374240f, -0.8763067f, -0.9921147f, -0.9685832f,
    -0.8090170f, -0.5358268f, -0.1873813f, 0.1873813f, 0.5358268f, 0.8090170f, 0.9685832f, 0.9921147f, 0.8763067f, 0.6374240f,
    0.3090170f, -0.0627905f, -0.4257793f, -0.7289686f, -0.9297765f, -1.0000000f, -0.9297765f, -0.7289686f, -0.4257793f, -0.0627905f,
    0.3090170f, 0.6374240f, 0.8763067f, 0.9921147f, 0.9685832f, 0.8090170f, 0.5358268f, 0.1873813f, -0.1873813f, -0.5358268f,
    -0.8090170f, -0.9685832f, -0.9921147f, -0.8763067f, -0.6374240f, -0.3090170f, 0.0627905f, 0.4257793f, 0.7289686f, 0.9297765f
  }
};

static const float GAIT_DFT_SIN[3][GAIT_WIN_SIZE] = {
  {
    0.0000000f, 0.1253332f, 0.2486899f, 0.3681245f, 0.4817537f, 0.5877852f, 0.6845471f, 0.7705132f, 0.8443279f, 0.9048271f,
    0.9510565f, 0.9822872f, 0.9980267f, 0.9980267f, 0.9822872f, 0.9510565f, 0.9048271f, 0.8443279f, 0.7705132f, 0.6845471f,
    0.5877852f, 0.4817537f, 0.3681245f, 0.2486899f, 0.1253332f, 0.0000000f, -0.1253332f, -0.2486899f, -0.3681245f, -0.4817537f,
    -0.5877852f, -0.6845471f, -0.7705132f, -0.8443279f, -0.9048271f, -0.9510565f, -0.9822872f, -0.9980267f, -0.9980267f, -0.9822872f,
    -0.9510565f, -0.9048271f, -0.8443279f, -0.7705132f, -0.6845471f, -0.5877852f, -0.4817537f, -0.3681245f, -0.2486899f, -0.1253332f
  },
  {
    0.0000000f, 0.2486899f, 0.4817537f, 0.6845471f, 0.8443279f, 0.9510565f, 0.9980267f, 0.9822872f, 0.9048271f, 0.7705132f,
    0.5877852f, 0.3681245f, 0.1253332f, -0.1253332f, -0.3681245f, -0.5877852f, -0.7705132f, -0.9048271f, -0.9822872f, -0.9980267f,
    -0.9510565f, -0.8443279f, -0.6845471f, -0.4817537f, -0.2486899f, -0.0000000f, 0.2486899f, 0.4817537f, 0.6845471f, 0.8443279f,
    0.9510565f, 0.9980267f, 0.9822872f, 0.9048271f, 0.7705132f, 0.5877852f, 0.3681245f, 0.1253332f, -0.1253332f, -0.3681245f,
    -0.5877852f, -0.7705132f, -0.9048271f, -0.9822872f, -0.9980267f, -0.9510565f, -0.8443279f, -0.6845471f, -0.4817537f, -0.2486899f
  },
  {
    0.0000000f, 0.3681245f, 0.6845471f, 0.9048271f, 0.9980267f, 0.9510565f, 0.7705132f, 0.4817537f, 0.1253332f, -0.2486899f,
    -0.5877852f, -0.8443279f, -0.9822872f, -0.9822872f, -0.8443279f, -0.5877852f, -0.2486899f, 0.1253332f, 0.4817537f, 0.7705132f,
    0.9510565f, 0.9980267f, 0.9048271f, 0.6845471f, 0.3681245f, 0.0000000f, -0.3681245f, -0.6845471f, -0.9048271f, -0.9980267f,
    -0.9510565f, -0.7705132f, -0.4817537f, -0.1253332f, 0.2486899f, 0.5877852f, 0.8443279f, 0.9822872f, 0.9822872f, 0.8443279f,
    0.5877852f, 0.2486899f, -0.1253332f, -0.4817537f, -0.7705132f, -0.9510565f, -0.9980267f, -0.9048271f, -0.6845471f, -0.3681245f
  }
};

static inline float gait_fabsf(float x) {
    return (x < 0.0f) ? -x : x;
}

/* Zero-dependency IEEE-754 float32 sqrt (avoids missing sqrtf in bare-metal Hi3861 -lm_flash) */
static inline float gait_sqrtf(float x) {
    if (x <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } v;
    v.f = x;
    v.u = (v.u >> 1) + 0x1FC00000U;
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
}

static inline float gait_axis_std(const float *arr, int n) {
    float inv_n = 1.0f / (float)n;
    float sum = 0.0f;
    for (int i = 0; i < n; ++i) sum += arr[i];
    float mean = sum * inv_n;
    float sq = 0.0f;
    for (int i = 0; i < n; ++i) {
        float d = arr[i] - mean;
        sq += d * d;
    }
    return gait_sqrtf(sq * inv_n);
}

static inline float gait_axis_ptp(const float *arr, int n) {
    float lo = 1e9f;
    float hi = -1e9f;
    for (int i = 0; i < n; ++i) {
        if (arr[i] < lo) lo = arr[i];
        if (arr[i] > hi) hi = arr[i];
    }
    return hi - lo;
}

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
) {
    const int n = GAIT_WIN_SIZE;
    const float inv_n = 1.0f / (float)n;
    float amag[GAIT_WIN_SIZE];
    float d[GAIT_WIN_SIZE];

    float amag_sum = 0.0f;
    float amag_min = 1e9f;
    float amag_max = -1e9f;
    for (int i = 0; i < n; ++i) {
        float m = gait_sqrtf(ax[i] * ax[i] + ay[i] * ay[i] + az[i] * az[i]);
        amag[i] = m;
        amag_sum += m;
        if (m < amag_min) amag_min = m;
        if (m > amag_max) amag_max = m;
    }
    float amag_mean = amag_sum * inv_n;
    float amag_ptp = amag_max - amag_min;

    float total_ac_energy = 0.0f;
    float amag_abs_sum = 0.0f;
    float m4_sum = 0.0f;
    for (int i = 0; i < n; ++i) {
        float di = amag[i] - amag_mean;
        float d2 = di * di;
        d[i] = di;
        total_ac_energy += d2;
        m4_sum += d2 * d2;
        amag_abs_sum += gait_fabsf(di);
    }
    float var = total_ac_energy * inv_n;
    float amag_std = gait_sqrtf(var);
    float amag_mad = amag_abs_sum * inv_n;

    float amag_kurt = 3.0f;
    if (var > 1e-6f) {
        amag_kurt = (m4_sum * inv_n) / (var * var + 1e-8f);
        if (amag_kurt > 30.0f) amag_kurt = 30.0f;
    }

    int zcr_cnt = 0;
    float diff_sum = 0.0f;
    for (int i = 1; i < n; ++i) {
        if ((d[i - 1] >= 0.0f && d[i] < 0.0f) || (d[i - 1] < 0.0f && d[i] >= 0.0f)) {
            zcr_cnt++;
        }
        diff_sum += gait_fabsf(amag[i] - amag[i - 1]);
    }
    float amag_zcr = (float)zcr_cnt / (float)(n - 1);
    float amag_diff_mean = diff_sum / (float)(n - 1);

    float gait_power = 0.0f;
    for (int k = 0; k < 3; ++k) {
        float re = 0.0f;
        float im = 0.0f;
        for (int i = 0; i < n; ++i) {
            re += d[i] * GAIT_DFT_COS[k][i];
            im += d[i] * GAIT_DFT_SIN[k][i];
        }
        gait_power += 2.0f * inv_n * (re * re + im * im);
    }
    float amag_gait_ratio = gait_power / (total_ac_energy + 1e-6f);
    if (amag_gait_ratio > 1.0f) amag_gait_ratio = 1.0f;
    float amag_gait_amp = gait_sqrtf(gait_power > 0.0f ? (gait_power * inv_n) : 0.0f);

    float acc_xyz_std_sum = gait_axis_std(ax, n) + gait_axis_std(ay, n) + gait_axis_std(az, n);
    float amag_to_xyz_ratio = amag_std / (acc_xyz_std_sum + 1e-4f);

    float gz_abs_sum = 0.0f;
    float gz_max_abs = 0.0f;
    for (int i = 0; i < n; ++i) {
        float ga = gait_fabsf(gz[i]);
        gz_abs_sum += ga;
        if (ga > gz_max_abs) gz_max_abs = ga;
    }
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
}


/* Model type: Shallow RandomForest (16 trees, zero scaler/expf needed) */
#define GAIT_MODEL_NAME          "shallow_rf"
#define GAIT_DEFAULT_THRESHOLD   0.8000f
#define GAIT_DEADZONE_AMAG_STD   0.0250f

static inline float gait_rf_tree_0(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2999503f) {
        if (feat[9] <= 5.0879998f) {
            if (feat[2] <= 0.0303736f) {
                return 0.0000000f;
            } else {
                return 0.1987883f;
            }
        } else {
            if (feat[8] <= 0.2081502f) {
                if (feat[1] <= 0.1779274f) {
                    if (feat[9] <= 23.3439980f) {
                        return 0.0000000f;
                    } else {
                        return 0.4781058f;
                    }
                } else {
                    if (feat[5] <= 0.1447870f) {
                        return 0.4981025f;
                    } else {
                        return 0.0397096f;
                    }
                }
            } else {
                if (feat[4] <= 0.0166970f) {
                    if (feat[1] <= 0.1765214f) {
                        return 0.0000000f;
                    } else {
                        return 0.2984085f;
                    }
                } else {
                    if (feat[14] <= 22.5499992f) {
                        return 0.9177965f;
                    } else {
                        return 0.3461063f;
                    }
                }
            }
        }
    } else {
        if (feat[12] <= 4.5068526f) {
            if (feat[8] <= 0.4769194f) {
                if (feat[14] <= 31.0499992f) {
                    if (feat[15] <= 6.3713732f) {
                        return 0.9608264f;
                    } else {
                        return 0.6346054f;
                    }
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[8] <= 0.4859799f) {
                    return 0.4267136f;
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[11] <= 55.4000015f) {
                if (feat[13] <= 2.9068356f) {
                    return 0.1656151f;
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[1] <= 0.7406498f) {
                    if (feat[6] <= 0.0424768f) {
                        return 0.0000000f;
                    } else {
                        return 0.7282302f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_1(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.1910710f) {
        if (feat[11] <= 60.4500008f) {
            if (feat[9] <= 10.0799999f) {
                if (feat[10] <= 9.0032043f) {
                    return 0.0000000f;
                } else {
                    if (feat[5] <= 0.3560965f) {
                        return 0.1987883f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                return 0.2841678f;
            }
        } else {
            if (feat[11] <= 127.9499969f) {
                if (feat[5] <= 0.3256164f) {
                    return 0.7485741f;
                } else {
                    return 1.0000000f;
                }
            } else {
                if (feat[1] <= 0.1387239f) {
                    return 0.3316488f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    } else {
        if (feat[12] <= 4.0842075f) {
            if (feat[11] <= 27.8499985f) {
                if (feat[12] <= 0.6688269f) {
                    return 0.1656151f;
                } else {
                    if (feat[14] <= 22.7500000f) {
                        return 1.0000000f;
                    } else {
                        return 0.7485741f;
                    }
                }
            } else {
                if (feat[1] <= 0.7923369f) {
                    if (feat[10] <= 11.2430029f) {
                        return 0.4623984f;
                    } else {
                        return 0.8943124f;
                    }
                } else {
                    if (feat[14] <= 22.0000000f) {
                        return 0.4267136f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        } else {
            if (feat[2] <= 0.0604762f) {
                if (feat[10] <= 53.1136284f) {
                    if (feat[3] <= 0.1326531f) {
                        return 1.0000000f;
                    } else {
                        return 0.2349964f;
                    }
                } else {
                    if (feat[3] <= 0.1530612f) {
                        return 0.2339312f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[7] <= 0.5154392f) {
                    if (feat[3] <= 0.1326531f) {
                        return 0.7764631f;
                    } else {
                        return 0.3316488f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_2(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[6] <= 0.0368454f) {
        if (feat[14] <= 8.3500004f) {
            return 0.0000000f;
        } else {
            if (feat[10] <= 43.4651413f) {
                if (feat[15] <= 2.7049742f) {
                    if (feat[13] <= 2.7953706f) {
                        return 0.2399922f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[12] <= 3.9385939f) {
                        return 0.8741675f;
                    } else {
                        return 0.1774608f;
                    }
                }
            } else {
                if (feat[7] <= 0.2204892f) {
                    return 0.5981770f;
                } else {
                    if (feat[3] <= 0.1734694f) {
                        return 0.2984085f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    } else {
        if (feat[14] <= 23.3499985f) {
            if (feat[6] <= 0.1538787f) {
                if (feat[12] <= 3.9438231f) {
                    if (feat[1] <= 0.1886595f) {
                        return 0.0000000f;
                    } else {
                        return 0.9881118f;
                    }
                } else {
                    return 0.6232194f;
                }
            } else {
                if (feat[4] <= 0.0539555f) {
                    return 0.2209131f;
                } else {
                    if (feat[8] <= 0.4752540f) {
                        return 1.0000000f;
                    } else {
                        return 0.5981770f;
                    }
                }
            }
        } else {
            if (feat[10] <= 20.6443939f) {
                if (feat[1] <= 0.4896766f) {
                    if (feat[14] <= 28.6499996f) {
                        return 0.4981025f;
                    } else {
                        return 0.1241722f;
                    }
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[6] <= 0.0464440f) {
                    if (feat[10] <= 51.4802551f) {
                        return 0.5536807f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[2] <= 0.1302277f) {
                        return 0.6167642f;
                    } else {
                        return 0.0551586f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_3(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0265685f) {
        if (feat[0] <= 0.0275319f) {
            return 0.0000000f;
        } else {
            if (feat[2] <= 0.0252127f) {
                return 0.2984085f;
            } else {
                return 0.0000000f;
            }
        }
    } else {
        if (feat[7] <= 0.3275782f) {
            if (feat[14] <= 24.0500011f) {
                if (feat[1] <= 0.1859035f) {
                    if (feat[14] <= 17.5999985f) {
                        return 0.6649778f;
                    } else {
                        return 0.0763859f;
                    }
                } else {
                    if (feat[4] <= 0.0491113f) {
                        return 0.9632152f;
                    } else {
                        return 0.4425711f;
                    }
                }
            } else {
                if (feat[5] <= 0.3642793f) {
                    if (feat[9] <= 55.8140030f) {
                        return 0.0230840f;
                    } else {
                        return 0.1656151f;
                    }
                } else {
                    if (feat[9] <= 23.1200008f) {
                        return 0.1602662f;
                    } else {
                        return 0.7257646f;
                    }
                }
            }
        } else {
            if (feat[2] <= 0.0636182f) {
                if (feat[0] <= 0.0761347f) {
                    return 0.0000000f;
                } else {
                    return 0.1987883f;
                }
            } else {
                if (feat[0] <= 0.2445663f) {
                    if (feat[3] <= 0.1734694f) {
                        return 0.8094380f;
                    } else {
                        return 0.2485795f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_4(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[13] <= 0.7195336f) {
        return 0.0000000f;
    } else {
        if (feat[14] <= 26.0000000f) {
            if (feat[4] <= 0.0140634f) {
                if (feat[14] <= 18.1499996f) {
                    return 0.0000000f;
                } else {
                    if (feat[10] <= 10.7120037f) {
                        return 0.0000000f;
                    } else {
                        return 0.7485741f;
                    }
                }
            } else {
                if (feat[1] <= 0.2028545f) {
                    if (feat[9] <= 10.0799999f) {
                        return 0.1295763f;
                    } else {
                        return 0.8083507f;
                    }
                } else {
                    if (feat[12] <= 4.5166187f) {
                        return 0.9550745f;
                    } else {
                        return 0.2485795f;
                    }
                }
            }
        } else {
            if (feat[8] <= 0.1986485f) {
                if (feat[10] <= 57.4983292f) {
                    if (feat[10] <= 41.8072510f) {
                        return 0.0000000f;
                    } else {
                        return 0.2734893f;
                    }
                } else {
                    if (feat[4] <= 0.0217089f) {
                        return 0.1987883f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[9] <= 28.5680008f) {
                    if (feat[5] <= 0.5738783f) {
                        return 0.0220579f;
                    } else {
                        return 0.2281688f;
                    }
                } else {
                    if (feat[3] <= 0.1734694f) {
                        return 0.8410934f;
                    } else {
                        return 0.3944120f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_5(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0288519f) {
        if (feat[10] <= 14.7095432f) {
            return 0.0000000f;
        } else {
            if (feat[0] <= 0.0297559f) {
                return 0.7485741f;
            } else {
                if (feat[14] <= 29.3999996f) {
                    return 0.4981025f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    } else {
        if (feat[14] <= 24.1499996f) {
            if (feat[8] <= 0.4945055f) {
                if (feat[1] <= 0.2028545f) {
                    if (feat[13] <= 2.4906068f) {
                        return 0.8838384f;
                    } else {
                        return 0.2485795f;
                    }
                } else {
                    if (feat[2] <= 0.1188354f) {
                        return 0.9912132f;
                    } else {
                        return 0.8468442f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[8] <= 0.1907810f) {
                if (feat[12] <= 6.7012057f) {
                    if (feat[11] <= 119.0999985f) {
                        return 0.0000000f;
                    } else {
                        return 0.4192035f;
                    }
                } else {
                    if (feat[5] <= 0.2813466f) {
                        return 0.1656151f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[9] <= 28.2859993f) {
                    if (feat[14] <= 28.0499992f) {
                        return 0.4505013f;
                    } else {
                        return 0.1268167f;
                    }
                } else {
                    if (feat[3] <= 0.1326531f) {
                        return 1.0000000f;
                    } else {
                        return 0.5761292f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_6(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.1875767f) {
        if (feat[10] <= 12.2520466f) {
            if (feat[2] <= 0.0282282f) {
                return 0.0000000f;
            } else {
                if (feat[4] <= 0.0175048f) {
                    return 0.0000000f;
                } else {
                    return 0.1656151f;
                }
            }
        } else {
            if (feat[15] <= 2.5120988f) {
                if (feat[9] <= 59.6989975f) {
                    return 1.0000000f;
                } else {
                    return 0.5695688f;
                }
            } else {
                if (feat[4] <= 0.0181072f) {
                    if (feat[10] <= 38.5346031f) {
                        return 1.0000000f;
                    } else {
                        return 0.2485795f;
                    }
                } else {
                    if (feat[12] <= 6.0397711f) {
                        return 0.1656151f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    } else {
        if (feat[9] <= 12.3010006f) {
            if (feat[14] <= 28.6499996f) {
                if (feat[7] <= 0.1268885f) {
                    return 0.3316488f;
                } else {
                    if (feat[14] <= 27.3999996f) {
                        return 0.9902809f;
                    } else {
                        return 0.6649778f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[3] <= 0.1734694f) {
                if (feat[12] <= 5.8729277f) {
                    if (feat[4] <= 0.0639582f) {
                        return 0.8551776f;
                    } else {
                        return 0.1419303f;
                    }
                } else {
                    if (feat[14] <= 52.5999985f) {
                        return 0.1461093f;
                    } else {
                        return 0.9160850f;
                    }
                }
            } else {
                if (feat[10] <= 38.1309433f) {
                    if (feat[14] <= 27.5499992f) {
                        return 0.6308873f;
                    } else {
                        return 0.0291959f;
                    }
                } else {
                    if (feat[11] <= 239.7500000f) {
                        return 0.0975441f;
                    } else {
                        return 1.0000000f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_7(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[0] <= 0.0441685f) {
        if (feat[7] <= 0.1334897f) {
            return 0.0000000f;
        } else {
            if (feat[8] <= 0.2027594f) {
                if (feat[14] <= 20.9500008f) {
                    return 0.4981025f;
                } else {
                    if (feat[6] <= 0.0248509f) {
                        return 0.0242103f;
                    } else {
                        return 0.2294246f;
                    }
                }
            } else {
                if (feat[2] <= 0.0311420f) {
                    if (feat[0] <= 0.0370071f) {
                        return 0.2984085f;
                    } else {
                        return 1.0000000f;
                    }
                } else {
                    return 0.1806918f;
                }
            }
        }
    } else {
        if (feat[8] <= 0.2376855f) {
            if (feat[8] <= 0.2070027f) {
                if (feat[9] <= 98.9179993f) {
                    if (feat[12] <= 6.6101952f) {
                        return 0.1324587f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    return 0.5695688f;
                }
            } else {
                if (feat[6] <= 0.0314404f) {
                    if (feat[15] <= 2.8327422f) {
                        return 0.0000000f;
                    } else {
                        return 0.1987883f;
                    }
                } else {
                    if (feat[1] <= 0.4083340f) {
                        return 0.6053310f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        } else {
            if (feat[14] <= 24.0500011f) {
                if (feat[0] <= 0.1764646f) {
                    if (feat[4] <= 0.0187414f) {
                        return 0.7987828f;
                    } else {
                        return 0.9847348f;
                    }
                } else {
                    if (feat[15] <= 2.7913127f) {
                        return 0.9084617f;
                    } else {
                        return 0.0827554f;
                    }
                }
            } else {
                if (feat[11] <= 113.9499969f) {
                    if (feat[8] <= 0.3762717f) {
                        return 0.3512097f;
                    } else {
                        return 0.0165427f;
                    }
                } else {
                    if (feat[4] <= 0.0698349f) {
                        return 0.8322765f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_8(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2033594f) {
        if (feat[11] <= 30.2000008f) {
            if (feat[1] <= 0.1544465f) {
                return 0.0000000f;
            } else {
                if (feat[9] <= 8.3600006f) {
                    if (feat[6] <= 0.0348344f) {
                        return 0.5981770f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[13] <= 2.5325484f) {
                if (feat[12] <= 2.4711123f) {
                    return 0.4981025f;
                } else {
                    if (feat[8] <= 0.2278441f) {
                        return 0.4981025f;
                    } else {
                        return 1.0000000f;
                    }
                }
            } else {
                if (feat[8] <= 0.1577975f) {
                    if (feat[15] <= 2.3918190f) {
                        return 0.2485795f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[2] <= 0.0302542f) {
                        return 0.6649778f;
                    } else {
                        return 0.1987883f;
                    }
                }
            }
        }
    } else {
        if (feat[10] <= 16.2064571f) {
            if (feat[11] <= 32.2999992f) {
                if (feat[10] <= 10.9963551f) {
                    if (feat[7] <= 0.1323638f) {
                        return 0.7485741f;
                    } else {
                        return 0.9958874f;
                    }
                } else {
                    if (feat[13] <= 3.8195131f) {
                        return 1.0000000f;
                    } else {
                        return 0.4596527f;
                    }
                }
            } else {
                if (feat[7] <= 0.2898424f) {
                    if (feat[8] <= 0.3680846f) {
                        return 0.9267592f;
                    } else {
                        return 0.1656151f;
                    }
                } else {
                    if (feat[3] <= 0.1326531f) {
                        return 0.5481207f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        } else {
            if (feat[7] <= 0.5510828f) {
                if (feat[14] <= 26.2500000f) {
                    if (feat[10] <= 16.7973633f) {
                        return 0.3732227f;
                    } else {
                        return 0.8834312f;
                    }
                } else {
                    if (feat[3] <= 0.1326531f) {
                        return 0.7427384f;
                    } else {
                        return 0.2046442f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_9(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[6] <= 0.0358829f) {
        if (feat[15] <= 2.7284026f) {
            if (feat[10] <= 7.0114622f) {
                return 0.0000000f;
            } else {
                if (feat[10] <= 55.0152206f) {
                    if (feat[14] <= 19.2999992f) {
                        return 0.8170500f;
                    } else {
                        return 0.1135196f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[14] <= 28.7000008f) {
                if (feat[4] <= 0.0156682f) {
                    if (feat[6] <= 0.0248458f) {
                        return 0.0000000f;
                    } else {
                        return 0.5981770f;
                    }
                } else {
                    if (feat[13] <= 1.6591223f) {
                        return 1.0000000f;
                    } else {
                        return 0.6382494f;
                    }
                }
            } else {
                if (feat[10] <= 43.6676865f) {
                    return 0.0763859f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    } else {
        if (feat[14] <= 24.1499996f) {
            if (feat[8] <= 0.5000696f) {
                if (feat[4] <= 0.0166137f) {
                    if (feat[10] <= 6.2850194f) {
                        return 0.4981025f;
                    } else {
                        return 0.1656151f;
                    }
                } else {
                    if (feat[12] <= 4.0531960f) {
                        return 0.9918963f;
                    } else {
                        return 0.4981025f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[9] <= 100.9520111f) {
                if (feat[4] <= 0.0578405f) {
                    if (feat[9] <= 66.0189972f) {
                        return 0.4535637f;
                    } else {
                        return 0.1211408f;
                    }
                } else {
                    if (feat[1] <= 0.6719964f) {
                        return 0.1241722f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                return 1.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_10(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0224974f) {
        return 0.0000000f;
    } else {
        if (feat[12] <= 5.0773520f) {
            if (feat[4] <= 0.0639469f) {
                if (feat[13] <= 5.5138721f) {
                    if (feat[1] <= 0.2045576f) {
                        return 0.4488258f;
                    } else {
                        return 0.9314759f;
                    }
                } else {
                    if (feat[15] <= 3.6196451f) {
                        return 0.0000000f;
                    } else {
                        return 0.3316488f;
                    }
                }
            } else {
                if (feat[13] <= 3.2125430f) {
                    if (feat[15] <= 3.0537677f) {
                        return 0.7987828f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[9] <= 100.9520111f) {
                if (feat[0] <= 0.0686729f) {
                    if (feat[7] <= 0.2451493f) {
                        return 0.3981797f;
                    } else {
                        return 0.0336506f;
                    }
                } else {
                    if (feat[5] <= 0.3989508f) {
                        return 0.1307141f;
                    } else {
                        return 0.4647780f;
                    }
                }
            } else {
                return 1.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_11(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2569410f) {
        if (feat[11] <= 19.3500004f) {
            if (feat[6] <= 0.0249053f) {
                if (feat[2] <= 0.0264106f) {
                    return 0.0000000f;
                } else {
                    if (feat[6] <= 0.0214673f) {
                        return 0.1656151f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[1] <= 0.2014937f) {
                    return 0.0000000f;
                } else {
                    return 0.6649778f;
                }
            }
        } else {
            if (feat[11] <= 130.7500000f) {
                if (feat[12] <= 5.5316491f) {
                    if (feat[9] <= 22.5499992f) {
                        return 0.5519699f;
                    } else {
                        return 1.0000000f;
                    }
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[7] <= 0.2959675f) {
                    if (feat[13] <= 3.3445601f) {
                        return 0.0584047f;
                    } else {
                        return 0.6649778f;
                    }
                } else {
                    if (feat[10] <= 47.9683647f) {
                        return 0.1987883f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    } else {
        if (feat[12] <= 3.9647896f) {
            if (feat[2] <= 0.2176269f) {
                if (feat[10] <= 13.3338928f) {
                    if (feat[14] <= 27.3999996f) {
                        return 0.9879097f;
                    } else {
                        return 0.2485795f;
                    }
                } else {
                    if (feat[15] <= 4.0614386f) {
                        return 0.8572828f;
                    } else {
                        return 0.5435720f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[8] <= 0.3660830f) {
                if (feat[6] <= 0.0742290f) {
                    if (feat[12] <= 5.7511940f) {
                        return 0.6232194f;
                    } else {
                        return 0.2026543f;
                    }
                } else {
                    if (feat[3] <= 0.1530612f) {
                        return 0.9496382f;
                    } else {
                        return 0.6649778f;
                    }
                }
            } else {
                if (feat[5] <= 0.8372610f) {
                    return 0.0000000f;
                } else {
                    if (feat[12] <= 4.7964640f) {
                        return 0.8322765f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    }
}

static inline float gait_rf_tree_12(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0357952f) {
        if (feat[9] <= 5.0879998f) {
            if (feat[2] <= 0.0283891f) {
                return 0.0000000f;
            } else {
                return 0.2485795f;
            }
        } else {
            if (feat[12] <= 4.5731602f) {
                if (feat[11] <= 55.5500031f) {
                    if (feat[6] <= 0.0212748f) {
                        return 0.1354722f;
                    } else {
                        return 0.5481207f;
                    }
                } else {
                    return 1.0000000f;
                }
            } else {
                if (feat[1] <= 0.1509355f) {
                    if (feat[9] <= 67.8589935f) {
                        return 0.0000000f;
                    } else {
                        return 0.2841678f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        }
    } else {
        if (feat[14] <= 26.2500000f) {
            if (feat[6] <= 0.2357206f) {
                if (feat[10] <= 14.1358547f) {
                    if (feat[4] <= 0.0167340f) {
                        return 0.2841678f;
                    } else {
                        return 0.9939119f;
                    }
                } else {
                    if (feat[8] <= 0.2599435f) {
                        return 0.6801693f;
                    } else {
                        return 0.9401685f;
                    }
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[0] <= 0.0675220f) {
                if (feat[10] <= 50.9292450f) {
                    if (feat[2] <= 0.0490503f) {
                        return 0.3618818f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[1] <= 0.2127390f) {
                        return 0.1987883f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[1] <= 0.7502803f) {
                    if (feat[5] <= 0.3547327f) {
                        return 0.0684797f;
                    } else {
                        return 0.6108098f;
                    }
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_13(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.1875767f) {
        if (feat[10] <= 9.0032043f) {
            return 0.0000000f;
        } else {
            if (feat[8] <= 0.1735064f) {
                if (feat[15] <= 2.5120988f) {
                    if (feat[8] <= 0.1370871f) {
                        return 0.1419303f;
                    } else {
                        return 0.5981770f;
                    }
                } else {
                    if (feat[3] <= 0.1938775f) {
                        return 0.1656151f;
                    } else {
                        return 0.0000000f;
                    }
                }
            } else {
                if (feat[2] <= 0.0300949f) {
                    return 1.0000000f;
                } else {
                    return 0.1419303f;
                }
            }
        }
    } else {
        if (feat[11] <= 47.5999985f) {
            if (feat[12] <= 4.7381334f) {
                if (feat[14] <= 28.6499996f) {
                    if (feat[10] <= 14.6455231f) {
                        return 0.9775499f;
                    } else {
                        return 0.6068863f;
                    }
                } else {
                    return 0.0000000f;
                }
            } else {
                return 0.0827554f;
            }
        } else {
            if (feat[12] <= 6.2730427f) {
                if (feat[4] <= 0.0769731f) {
                    if (feat[15] <= 6.2780809f) {
                        return 0.7629613f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[9] <= 102.9500122f) {
                    if (feat[0] <= 0.1003867f) {
                        return 0.0640595f;
                    } else {
                        return 0.3775250f;
                    }
                } else {
                    return 1.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_14(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[0] <= 0.0443210f) {
        if (feat[0] <= 0.0348153f) {
            if (feat[12] <= 1.7653770f) {
                return 0.0000000f;
            } else {
                if (feat[14] <= 19.2500000f) {
                    return 0.5695688f;
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[8] <= 0.1721291f) {
                if (feat[3] <= 0.1734694f) {
                    return 0.3981797f;
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[3] <= 0.1734694f) {
                    if (feat[1] <= 0.1803389f) {
                        return 0.4148230f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[9] <= 7.9679995f) {
                        return 1.0000000f;
                    } else {
                        return 0.6649778f;
                    }
                }
            }
        }
    } else {
        if (feat[1] <= 0.9256806f) {
            if (feat[8] <= 0.2365082f) {
                if (feat[8] <= 0.1907929f) {
                    if (feat[0] <= 0.0522922f) {
                        return 0.1528607f;
                    } else {
                        return 0.0000000f;
                    }
                } else {
                    if (feat[3] <= 0.1326531f) {
                        return 0.9328595f;
                    } else {
                        return 0.3589074f;
                    }
                }
            } else {
                if (feat[14] <= 24.0500011f) {
                    if (feat[1] <= 0.1887574f) {
                        return 0.0000000f;
                    } else {
                        return 0.9812126f;
                    }
                } else {
                    if (feat[10] <= 19.9982605f) {
                        return 0.2161027f;
                    } else {
                        return 0.7127342f;
                    }
                }
            }
        } else {
            return 0.0000000f;
        }
    }
}

static inline float gait_rf_tree_15(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.1907178f) {
        if (feat[11] <= 30.2000008f) {
            if (feat[12] <= 2.9595928f) {
                return 0.0000000f;
            } else {
                if (feat[3] <= 0.2142857f) {
                    return 0.0000000f;
                } else {
                    return 0.1419303f;
                }
            }
        } else {
            if (feat[11] <= 126.3000031f) {
                if (feat[10] <= 19.9948730f) {
                    return 0.3316488f;
                } else {
                    if (feat[14] <= 23.9499989f) {
                        return 1.0000000f;
                    } else {
                        return 0.5981770f;
                    }
                }
            } else {
                if (feat[13] <= 3.9512072f) {
                    return 0.0000000f;
                } else {
                    if (feat[12] <= 7.6017876f) {
                        return 0.8322765f;
                    } else {
                        return 0.0000000f;
                    }
                }
            }
        }
    } else {
        if (feat[8] <= 0.2371603f) {
            if (feat[11] <= 239.7500000f) {
                if (feat[12] <= 4.5447454f) {
                    if (feat[11] <= 92.8000031f) {
                        return 0.5981770f;
                    } else {
                        return 1.0000000f;
                    }
                } else {
                    if (feat[14] <= 29.5999985f) {
                        return 0.2841678f;
                    } else {
                        return 0.0860156f;
                    }
                }
            } else {
                return 1.0000000f;
            }
        } else {
            if (feat[2] <= 0.1990562f) {
                if (feat[14] <= 27.9500008f) {
                    if (feat[8] <= 0.4859799f) {
                        return 0.9346025f;
                    } else {
                        return 0.2485795f;
                    }
                } else {
                    if (feat[9] <= 23.8379974f) {
                        return 0.1753702f;
                    } else {
                        return 0.7605251f;
                    }
                }
            } else {
                if (feat[4] <= 0.0610811f) {
                    return 0.2841678f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_predict_proba(const float feat[GAIT_NUM_FEATURES]) {
    float prob_sum = 0.0f;
    prob_sum += gait_rf_tree_0(feat);
    prob_sum += gait_rf_tree_1(feat);
    prob_sum += gait_rf_tree_2(feat);
    prob_sum += gait_rf_tree_3(feat);
    prob_sum += gait_rf_tree_4(feat);
    prob_sum += gait_rf_tree_5(feat);
    prob_sum += gait_rf_tree_6(feat);
    prob_sum += gait_rf_tree_7(feat);
    prob_sum += gait_rf_tree_8(feat);
    prob_sum += gait_rf_tree_9(feat);
    prob_sum += gait_rf_tree_10(feat);
    prob_sum += gait_rf_tree_11(feat);
    prob_sum += gait_rf_tree_12(feat);
    prob_sum += gait_rf_tree_13(feat);
    prob_sum += gait_rf_tree_14(feat);
    prob_sum += gait_rf_tree_15(feat);
    return prob_sum / 16.0f;
}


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
) {
    float feat[GAIT_NUM_FEATURES];
    gait_extract_features_50hz(ax, ay, az, gz, roll, pitch, feat);

    /* Hard low-amplitude deadzone: completely still -> prob = 0.0 without ambiguity */
    if (feat[0] < GAIT_DEADZONE_AMAG_STD) {
        if (out_prob) *out_prob = 0.0f;
        return 0U;
    }

    float prob = gait_predict_proba(feat);
    if (out_prob) *out_prob = prob;
    return (prob >= threshold) ? 1U : 0U;
}

/* ==================== Streaming 50Hz Motion Gate + Anti-Shake Step Counter ==================== */
#define GAIT_TRACKER_STRIDE           10U      /* 10 frames @ 50Hz = 0.2s inference update */
#define GAIT_TRACKER_VOTE_K           3U       /* 3-window majority vote anti-jitter (0.6s) */
#define GAIT_TRACKER_DEFAULT_THR      0.70f    /* Balanced anti-drift + slow_walk retention */
#define GAIT_PEAK_MIN_HEIGHT_G        1.10f    /* Foot-strike peak minimum |a| (g) */
#define GAIT_PEAK_MIN_SPAN_G          0.12f    /* Peak-to-valley prominence minimum (g) */
#define GAIT_MIN_STEP_INTERVAL_MS     320U     /* Physiological min interval between steps (ms) */
#define GAIT_STARTUP_RECOVER_MS       650U     /* Recover 1st step when gate flips 0 -> 1 */

typedef struct {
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
    uint32_t last_step_ms;
    uint8_t has_last_step;
    uint32_t pending_peak_ms;
    uint8_t has_pending_peak;

    /* Public outputs ready to serialize into UDP JSON */
    uint8_t mv;             /* 1 = FORWARD walking, 0 = STATIC (stop / shake / turn) */
    float mvp;              /* Latest P(FORWARD) probability in [0.0, 1.0] */
    uint32_t total_steps;   /* Cumulative anti-shake forward step counter */
} GaitStepTracker;

static inline void gait_tracker_init(GaitStepTracker *tr, float threshold) {
    if (!tr) return;
    for (int i = 0; i < GAIT_WIN_SIZE; ++i) {
        tr->ax[i] = 0.0f; tr->ay[i] = 0.0f; tr->az[i] = 1.0f;
        tr->gz[i] = 0.0f; tr->roll[i] = 0.0f; tr->pitch[i] = 0.0f;
    }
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
    tr->last_step_ms = 0U;
    tr->has_last_step = 0U;
    tr->pending_peak_ms = 0U;
    tr->has_pending_peak = 0U;

    tr->mv = 0U;
    tr->mvp = 0.0f;
    tr->total_steps = 0U;
}

/* Call on IMU timeout (has_imu==0): freezes mv/mvp cleanly while PRESERVING total_steps */
static inline void gait_tracker_on_timeout(GaitStepTracker *tr) {
    if (!tr) return;
    tr->count = 0U;
    tr->since_infer = 0U;
    tr->vote_cnt = 0U;
    tr->a_hist_cnt = 0U;
    tr->has_pending_peak = 0U;
    tr->mv = 0U;
    tr->mvp = 0.0f;
}

/* Push one 50Hz JY61P sample; updates tr->mv, tr->mvp, and tr->total_steps in place (<0.5ms). */
static inline void gait_tracker_push_50hz(
    GaitStepTracker *tr,
    float ax, float ay, float az,
    float gz, float roll, float pitch,
    uint32_t now_ms
) {
    if (!tr) return;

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
    if (tr->count >= GAIT_WIN_SIZE && tr->since_infer >= GAIT_TRACKER_STRIDE) {
        tr->since_infer = 0U;
        float w_ax[GAIT_WIN_SIZE], w_ay[GAIT_WIN_SIZE], w_az[GAIT_WIN_SIZE];
        float w_gz[GAIT_WIN_SIZE], w_r[GAIT_WIN_SIZE], w_p[GAIT_WIN_SIZE];
        for (uint16_t i = 0; i < GAIT_WIN_SIZE; ++i) {
            uint16_t idx = (uint16_t)((tr->head + i) % GAIT_WIN_SIZE);
            w_ax[i] = tr->ax[idx]; w_ay[i] = tr->ay[idx]; w_az[i] = tr->az[idx];
            w_gz[i] = tr->gz[idx]; w_r[i]  = tr->roll[idx]; w_p[i] = tr->pitch[idx];
        }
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

        /* Startup 1st-step recovery when gate opens 0 -> 1 within 0.65s */
        if (prev_mv == 0U && tr->mv == 1U && tr->has_pending_peak != 0U) {
            if ((now_ms - tr->pending_peak_ms) <= GAIT_STARTUP_RECOVER_MS) {
                if (tr->has_last_step == 0U ||
                    (tr->pending_peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS) {
                    tr->total_steps++;
                    tr->last_step_ms = tr->pending_peak_ms;
                    tr->has_last_step = 1U;
                }
            }
            tr->has_pending_peak = 0U;
        }
    }

    /* 3. Causal 3-point smoothed |a| + gated local peak detector */
    float amag = gait_sqrtf(ax * ax + ay * ay + az * az);
    if (tr->a_hist_cnt == 0U) {
        tr->a_hist[0] = amag; tr->a_hist[1] = amag; tr->a_hist[2] = amag;
        tr->a_hist_cnt = 1U;
        tr->sm_prev2 = amag;
        tr->sm_prev1 = amag;
        tr->valley_min = amag;
        return;
    }
    tr->a_hist[0] = tr->a_hist[1];
    tr->a_hist[1] = tr->a_hist[2];
    tr->a_hist[2] = amag;
    if (tr->a_hist_cnt < 3U) tr->a_hist_cnt++;
    float sm_cur = (tr->a_hist[0] + tr->a_hist[1] + tr->a_hist[2]) * (1.0f / 3.0f);
    if (sm_cur < tr->valley_min) tr->valley_min = sm_cur;

    if (tr->a_hist_cnt >= 3U) {
        uint8_t is_peak = (uint8_t)((tr->sm_prev1 > tr->sm_prev2) && (tr->sm_prev1 >= sm_cur));
        if (is_peak && tr->sm_prev1 >= GAIT_PEAK_MIN_HEIGHT_G) {
            float span = tr->sm_prev1 - tr->valley_min;
            uint32_t peak_ms = (now_ms >= 20U) ? (now_ms - 20U) : now_ms;
            uint8_t gap_ok = (uint8_t)(tr->has_last_step == 0U ||
                                       (peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS);
            if (span >= GAIT_PEAK_MIN_SPAN_G && gap_ok) {
                if (tr->mv == 1U) {
                    tr->total_steps++;
                    tr->last_step_ms = peak_ms;
                    tr->has_last_step = 1U;
                    tr->has_pending_peak = 0U;
                } else {
                    tr->pending_peak_ms = peak_ms;
                    tr->has_pending_peak = 1U;
                }
                tr->valley_min = sm_cur;
            }
        }
    }

    if (tr->has_pending_peak != 0U && (now_ms - tr->pending_peak_ms) > GAIT_STARTUP_RECOVER_MS) {
        tr->has_pending_peak = 0U;
    }

    tr->sm_prev2 = tr->sm_prev1;
    tr->sm_prev1 = sm_cur;
}

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_GAIT_BINARY_MODEL_H */
