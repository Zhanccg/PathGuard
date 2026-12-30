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
 * Unified deployment parameters (synced with deploy_config.json):
 *   threshold=0.7100, deadzone_std=0.0250, vote_k=3,
 *   peak_min_height_g=1.10, peak_min_span_g=0.12,
 *   min_step_interval_ms=320, startup_recover_ms=650
 *
 * Integration in cane_main_app.c:
 *   Call gait_tracker_push_50hz(&s_gait_tracker, ax, ay, az, gz, roll, pitch, now_ms)
 *   and append "mv","mvp","steps","step_ts","step_span" to UDP :8888 JSON.
 */

#ifndef PATHGUARD_GAIT_BINARY_MODEL_H
#define PATHGUARD_GAIT_BINARY_MODEL_H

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


/* Model type: Shallow RandomForest (12 trees, zero scaler/expf needed) */
#define GAIT_MODEL_NAME          "shallow_rf"
#define GAIT_DEFAULT_THRESHOLD   0.7100f
#define GAIT_DEADZONE_AMAG_STD   0.0250f

static inline float gait_rf_tree_0(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2750851f) {
        if (feat[4] <= 0.0130109f) {
            if (feat[9] <= 7.8240004f) {
                return 0.0000000f;
            } else {
                return 0.1117722f;
            }
        } else {
            if (feat[8] <= 0.2076189f) {
                if (feat[1] <= 0.1803096f) {
                    return 0.3348186f;
                } else {
                    return 0.0643864f;
                }
            } else {
                if (feat[15] <= 2.8982658f) {
                    return 0.3586771f;
                } else {
                    return 0.9733282f;
                }
            }
        }
    } else {
        if (feat[14] <= 24.7999992f) {
            if (feat[8] <= 0.4889352f) {
                if (feat[11] <= 29.2999992f) {
                    return 1.0000000f;
                } else {
                    return 0.9666027f;
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[7] <= 0.3243677f) {
                if (feat[5] <= 0.3543460f) {
                    return 0.2740535f;
                } else {
                    return 0.9326241f;
                }
            } else {
                if (feat[12] <= 10.1874599f) {
                    return 0.1733685f;
                } else {
                    return 1.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_1(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.1578431f) {
        if (feat[11] <= 63.6500015f) {
            return 0.0000000f;
        } else {
            return 0.7156463f;
        }
    } else {
        if (feat[11] <= 27.8499985f) {
            if (feat[0] <= 0.0422547f) {
                return 0.1523754f;
            } else {
                if (feat[4] <= 0.0200058f) {
                    return 0.3861968f;
                } else {
                    return 0.9832857f;
                }
            }
        } else {
            if (feat[6] <= 0.2296728f) {
                if (feat[8] <= 0.2371603f) {
                    return 0.2970558f;
                } else {
                    return 0.7532939f;
                }
            } else {
                return 0.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_2(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[6] <= 0.0369491f) {
        if (feat[14] <= 7.8999996f) {
            return 0.0000000f;
        } else {
            if (feat[10] <= 7.9851794f) {
                if (feat[15] <= 3.1050954f) {
                    return 0.0000000f;
                } else {
                    return 0.2955056f;
                }
            } else {
                if (feat[13] <= 2.4501801f) {
                    return 0.6536868f;
                } else {
                    return 0.2109858f;
                }
            }
        }
    } else {
        if (feat[12] <= 6.4846001f) {
            if (feat[7] <= 0.5546625f) {
                if (feat[4] <= 0.0196487f) {
                    return 0.3861968f;
                } else {
                    return 0.9133364f;
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[14] <= 52.5999985f) {
                if (feat[6] <= 0.0538177f) {
                    return 0.0328914f;
                } else {
                    return 0.2393085f;
                }
            } else {
                return 1.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_3(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0359667f) {
        if (feat[14] <= 8.0000000f) {
            return 0.0000000f;
        } else {
            if (feat[7] <= 0.1619168f) {
                if (feat[4] <= 0.0149134f) {
                    return 0.1359173f;
                } else {
                    return 0.9096412f;
                }
            } else {
                if (feat[14] <= 19.2500000f) {
                    return 0.5572034f;
                } else {
                    return 0.0415876f;
                }
            }
        }
    } else {
        if (feat[7] <= 0.3264256f) {
            if (feat[14] <= 24.5999985f) {
                if (feat[4] <= 0.0472859f) {
                    return 0.9577180f;
                } else {
                    return 0.4562012f;
                }
            } else {
                if (feat[5] <= 0.3745631f) {
                    return 0.1933468f;
                } else {
                    return 0.6658228f;
                }
            }
        } else {
            if (feat[2] <= 0.0779730f) {
                if (feat[6] <= 0.0538389f) {
                    return 0.0411345f;
                } else {
                    return 0.2644545f;
                }
            } else {
                if (feat[6] <= 0.2302797f) {
                    return 0.7998874f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_4(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[13] <= 0.7010955f) {
        return 0.0000000f;
    } else {
        if (feat[14] <= 26.2500000f) {
            if (feat[4] <= 0.0188448f) {
                if (feat[8] <= 0.2148340f) {
                    return 0.4562012f;
                } else {
                    return 0.1359173f;
                }
            } else {
                if (feat[1] <= 1.1078442f) {
                    return 0.9576052f;
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[12] <= 10.9098291f) {
                if (feat[12] <= 7.5586591f) {
                    return 0.2774822f;
                } else {
                    return 0.0664925f;
                }
            } else {
                return 1.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_5(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0315099f) {
        if (feat[10] <= 8.9524136f) {
            return 0.0000000f;
        } else {
            if (feat[0] <= 0.0382253f) {
                if (feat[14] <= 21.8999996f) {
                    return 1.0000000f;
                } else {
                    return 0.2740535f;
                }
            } else {
                return 0.1117722f;
            }
        }
    } else {
        if (feat[14] <= 27.3999996f) {
            if (feat[8] <= 0.4892510f) {
                if (feat[1] <= 0.2045576f) {
                    return 0.4402410f;
                } else {
                    return 0.9578426f;
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[15] <= 2.9774652f) {
                if (feat[2] <= 0.0630870f) {
                    return 0.0250381f;
                } else {
                    return 0.1817135f;
                }
            } else {
                if (feat[0] <= 0.1611796f) {
                    return 0.4882104f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_6(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2033441f) {
        if (feat[10] <= 19.9948730f) {
            if (feat[2] <= 0.0282242f) {
                return 0.0000000f;
            } else {
                if (feat[4] <= 0.0166970f) {
                    return 0.0000000f;
                } else {
                    return 0.1523754f;
                }
            }
        } else {
            if (feat[5] <= 0.4772241f) {
                if (feat[9] <= 73.6639938f) {
                    return 1.0000000f;
                } else {
                    return 0.0000000f;
                }
            } else {
                return 1.0000000f;
            }
        }
    } else {
        if (feat[2] <= 0.2124742f) {
            if (feat[10] <= 48.8214989f) {
                if (feat[14] <= 33.8999977f) {
                    return 0.9437042f;
                } else {
                    return 0.2644545f;
                }
            } else {
                if (feat[3] <= 0.1734694f) {
                    return 0.5791858f;
                } else {
                    return 0.0151141f;
                }
            }
        } else {
            return 0.0000000f;
        }
    }
}

static inline float gait_rf_tree_7(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[0] <= 0.0371729f) {
        if (feat[1] <= 0.1431217f) {
            if (feat[10] <= 8.1681623f) {
                return 0.0000000f;
            } else {
                return 0.1359173f;
            }
        } else {
            return 0.2740535f;
        }
    } else {
        if (feat[14] <= 26.2500000f) {
            if (feat[0] <= 0.0458327f) {
                if (feat[15] <= 2.6991172f) {
                    return 0.1226679f;
                } else {
                    return 0.6877101f;
                }
            } else {
                if (feat[0] <= 0.1960787f) {
                    return 0.9745252f;
                } else {
                    return 0.4855385f;
                }
            }
        } else {
            if (feat[6] <= 0.0476601f) {
                if (feat[7] <= 0.2487564f) {
                    return 0.6536868f;
                } else {
                    return 0.0533396f;
                }
            } else {
                if (feat[8] <= 0.3806358f) {
                    return 0.6007309f;
                } else {
                    return 0.0978641f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_8(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2070780f) {
        if (feat[11] <= 34.5499992f) {
            if (feat[1] <= 0.1544465f) {
                return 0.0000000f;
            } else {
                if (feat[1] <= 0.1837687f) {
                    return 0.1359173f;
                } else {
                    return 0.0000000f;
                }
            }
        } else {
            if (feat[7] <= 0.2461618f) {
                if (feat[5] <= 0.3488271f) {
                    return 0.6536868f;
                } else {
                    return 1.0000000f;
                }
            } else {
                return 0.0000000f;
            }
        }
    } else {
        if (feat[12] <= 4.1071301f) {
            if (feat[8] <= 0.4859088f) {
                if (feat[13] <= 5.6296663f) {
                    return 0.9806975f;
                } else {
                    return 0.0000000f;
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[14] <= 49.8499985f) {
                if (feat[14] <= 26.2000008f) {
                    return 1.0000000f;
                } else {
                    return 0.2136474f;
                }
            } else {
                return 1.0000000f;
            }
        }
    }
}

static inline float gait_rf_tree_9(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[4] <= 0.0158951f) {
        if (feat[9] <= 9.5849991f) {
            if (feat[5] <= 0.7861869f) {
                return 0.0000000f;
            } else {
                return 0.0949116f;
            }
        } else {
            return 0.3861968f;
        }
    } else {
        if (feat[10] <= 53.1697617f) {
            if (feat[14] <= 24.2999992f) {
                if (feat[7] <= 0.4683130f) {
                    return 0.9547055f;
                } else {
                    return 0.3206014f;
                }
            } else {
                if (feat[9] <= 17.6469994f) {
                    return 0.0430090f;
                } else {
                    return 0.4830029f;
                }
            }
        } else {
            if (feat[6] <= 0.0592095f) {
                if (feat[12] <= 6.6570091f) {
                    return 0.3100684f;
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[10] <= 80.7009888f) {
                    return 0.9041944f;
                } else {
                    return 0.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_10(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[2] <= 0.0359492f) {
        if (feat[12] <= 1.7251647f) {
            return 0.0000000f;
        } else {
            if (feat[8] <= 0.2921548f) {
                if (feat[13] <= 1.4990854f) {
                    return 0.7587998f;
                } else {
                    return 0.1188074f;
                }
            } else {
                return 1.0000000f;
            }
        }
    } else {
        if (feat[13] <= 4.2067480f) {
            if (feat[10] <= 38.6628113f) {
                if (feat[1] <= 0.1892205f) {
                    return 0.0000000f;
                } else {
                    return 0.9118952f;
                }
            } else {
                if (feat[5] <= 0.5337981f) {
                    return 0.2199987f;
                } else {
                    return 1.0000000f;
                }
            }
        } else {
            if (feat[12] <= 10.5729361f) {
                if (feat[15] <= 3.1618013f) {
                    return 0.0762264f;
                } else {
                    return 0.4499276f;
                }
            } else {
                if (feat[7] <= 0.4853076f) {
                    return 0.7156463f;
                } else {
                    return 1.0000000f;
                }
            }
        }
    }
}

static inline float gait_rf_tree_11(const float feat[GAIT_NUM_FEATURES]) {
    if (feat[1] <= 0.2183443f) {
        if (feat[11] <= 34.5499992f) {
            return 0.0000000f;
        } else {
            if (feat[10] <= 45.8621292f) {
                return 1.0000000f;
            } else {
                if (feat[5] <= 0.4580509f) {
                    return 0.0000000f;
                } else {
                    return 0.3861968f;
                }
            }
        }
    } else {
        if (feat[12] <= 5.1151919f) {
            if (feat[8] <= 0.4855930f) {
                if (feat[5] <= 0.9239544f) {
                    return 0.9451455f;
                } else {
                    return 0.1733685f;
                }
            } else {
                return 0.0000000f;
            }
        } else {
            if (feat[3] <= 0.1326531f) {
                if (feat[5] <= 0.8533221f) {
                    return 0.8785766f;
                } else {
                    return 0.0000000f;
                }
            } else {
                if (feat[9] <= 97.1539917f) {
                    return 0.1248151f;
                } else {
                    return 0.7905812f;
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
    return prob_sum / 12.0f;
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
#define GAIT_TRACKER_STRIDE           10U                      /* 10 frames @ 50Hz = 0.2s inference update */
#define GAIT_TRACKER_VOTE_K           3U                       /* majority vote anti-jitter window */
#define GAIT_TRACKER_DEFAULT_THR      GAIT_DEFAULT_THRESHOLD   /* Unified with validation-selected threshold */
#define GAIT_PEAK_MIN_HEIGHT_G        1.1000f                  /* Foot-strike peak minimum |a| (g) */
#define GAIT_PEAK_MIN_SPAN_G          0.1200f                  /* Peak-to-valley prominence minimum (g) */
#define GAIT_MIN_STEP_INTERVAL_MS     320U                     /* Physiological min interval between steps (ms) */
#define GAIT_STARTUP_RECOVER_MS       650U                     /* Recover 1st step when gate flips 0 -> 1 */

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
}

/* Call on IMU timeout (has_imu==0): freezes mv/mvp cleanly while PRESERVING total_steps & last_step_* */
static inline void gait_tracker_on_timeout(GaitStepTracker *tr) {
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
}

/**
 * @brief Push one 50Hz JY61P sample; updates mv, mvp, total_steps, last_step_ms, last_step_span_g.
 * @return 1 if an inference window ran on this call (for exact hi_get_us() profiling), 0 otherwise.
 */
static inline uint8_t gait_tracker_push_50hz(
    GaitStepTracker *tr,
    float ax, float ay, float az,
    float gz, float roll, float pitch,
    uint32_t now_ms
) {
    if (!tr) return 0U;
    uint8_t did_infer = 0U;

    /* 0. Track inter-frame gap status (0=normal ~20ms, 1=31..45ms single miss, 2=>45ms gap) */
    if (tr->has_last_push != 0U) {
        const uint32_t dt_ms = now_ms - tr->last_push_ms;
        if (dt_ms > 45U) {
            tr->gap_flag = 2U;
        } else if (dt_ms > 30U) {
            tr->gap_flag = 1U;
        } else {
            tr->gap_flag = 0U;
        }
    } else {
        tr->gap_flag = 0U;
        tr->has_last_push = 1U;
    }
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
    if (tr->count >= GAIT_WIN_SIZE && tr->since_infer >= GAIT_TRACKER_STRIDE) {
        tr->since_infer = 0U;
        did_infer = 1U;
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

        /* Startup 1st-step recovery when gate opens 0 -> 1 within GAIT_STARTUP_RECOVER_MS */
        if (prev_mv == 0U && tr->mv == 1U && tr->has_pending_peak != 0U) {
            if ((now_ms - tr->pending_peak_ms) <= GAIT_STARTUP_RECOVER_MS) {
                if (tr->has_last_step == 0U ||
                    (tr->pending_peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS) {
                    tr->total_steps++;
                    tr->last_step_ms = tr->pending_peak_ms;
                    tr->last_step_span_g = tr->pending_peak_span_g;
                    tr->has_last_step = 1U;
                }
            }
            tr->has_pending_peak = 0U;
            tr->pending_peak_span_g = 0.0f;
        }
    }

    /* 3. Causal 3-point smoothed |a| + ungated baseline & TinyML-gated peak detectors */
    float amag = gait_sqrtf(ax * ax + ay * ay + az * az);
    if (tr->a_hist_cnt == 0U) {
        tr->a_hist[0] = amag; tr->a_hist[1] = amag; tr->a_hist[2] = amag;
        tr->a_hist_cnt = 1U;
        tr->sm_prev2 = amag;
        tr->sm_prev1 = amag;
        tr->valley_min = amag;
        tr->raw_valley_min = amag;
        tr->clean_a = amag;
        return did_infer;
    }
    tr->a_hist[0] = tr->a_hist[1];
    tr->a_hist[1] = tr->a_hist[2];
    tr->a_hist[2] = amag;
    if (tr->a_hist_cnt < 3U) tr->a_hist_cnt++;
    float sm_cur = (tr->a_hist[0] + tr->a_hist[1] + tr->a_hist[2]) * (1.0f / 3.0f);
    tr->clean_a = sm_cur;
    if (sm_cur < tr->valley_min) tr->valley_min = sm_cur;
    if (sm_cur < tr->raw_valley_min) tr->raw_valley_min = sm_cur;

    if (tr->a_hist_cnt >= 3U) {
        uint8_t is_peak = (uint8_t)((tr->sm_prev1 > tr->sm_prev2) && (tr->sm_prev1 >= sm_cur));
        if (is_peak && tr->sm_prev1 >= GAIT_PEAK_MIN_HEIGHT_G) {
            uint32_t peak_ms = (now_ms >= 20U) ? (now_ms - 20U) : now_ms;

            /* (A) Legacy ungated peak counter (for frontend Before-vs-After comparison only) */
            float raw_span = tr->sm_prev1 - tr->raw_valley_min;
            uint8_t raw_gap_ok = (uint8_t)(tr->has_raw_last_step == 0U ||
                                           (peak_ms - tr->raw_last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS);
            if (raw_span >= GAIT_PEAK_MIN_SPAN_G && raw_gap_ok) {
                tr->raw_steps++;
                tr->raw_last_step_ms = peak_ms;
                tr->has_raw_last_step = 1U;
                tr->raw_valley_min = sm_cur;
            }

            /* (B) TinyML-gated anti-shake peak counter (drives real navigation & localization) */
            float span = tr->sm_prev1 - tr->valley_min;
            uint8_t gap_ok = (uint8_t)(tr->has_last_step == 0U ||
                                       (peak_ms - tr->last_step_ms) >= GAIT_MIN_STEP_INTERVAL_MS);
            if (span >= GAIT_PEAK_MIN_SPAN_G && gap_ok) {
                if (tr->mv == 1U) {
                    tr->total_steps++;
                    tr->last_step_ms = peak_ms;
                    tr->last_step_span_g = span;
                    tr->has_last_step = 1U;
                    tr->has_pending_peak = 0U;
                    tr->pending_peak_span_g = 0.0f;
                } else {
                    tr->pending_peak_ms = peak_ms;
                    tr->pending_peak_span_g = span;
                    tr->has_pending_peak = 1U;
                }
                tr->valley_min = sm_cur;
            }
        }
    }

    if (tr->has_pending_peak != 0U && (now_ms - tr->pending_peak_ms) > GAIT_STARTUP_RECOVER_MS) {
        tr->has_pending_peak = 0U;
        tr->pending_peak_span_g = 0.0f;
    }

    tr->sm_prev2 = tr->sm_prev1;
    tr->sm_prev1 = sm_cur;
    return did_infer;
}

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_GAIT_BINARY_MODEL_H */
