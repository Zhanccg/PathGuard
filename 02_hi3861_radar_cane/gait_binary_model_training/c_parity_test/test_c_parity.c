/* Compile & run in Ubuntu VM or Docker:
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
        printf("[%02d] py=%.5f  c=%.5f  diff=%.6f  cls=%d\n", i, py_prob, c_prob, err, c_cls);
    }
    printf("\nModel=%s  MaxProbDiff=%.6f  ClassMismatches=%d/%d\n",
           GAIT_MODEL_NAME, max_err, mismatch_cls, NUM_PARITY_SAMPLES);

    /* Also exercise GaitStepTracker streaming API to confirm zero warnings & clean ring-buffer execution */
    static GaitStepTracker tr;
    gait_tracker_init(&tr, GAIT_TRACKER_DEFAULT_THR);
    for (int i = 0; i < GAIT_WIN_SIZE; ++i) {
        gait_tracker_push_50hz(
            &tr,
            PARITY_SAMPLES[0].ax[i], PARITY_SAMPLES[0].ay[i], PARITY_SAMPLES[0].az[i],
            PARITY_SAMPLES[0].gz[i], PARITY_SAMPLES[0].roll[i], PARITY_SAMPLES[0].pitch[i],
            (uint32_t)(i * 20)
        );
    }
    printf("Tracker smoke: mv=%u  mvp=%.4f  steps=%u\n",
           (unsigned int)tr.mv, tr.mvp, (unsigned int)tr.total_steps);
    gait_tracker_on_timeout(&tr);

    if (max_err < 1e-3f && mismatch_cls == 0) {
        printf("PARITY CHECK PASSED! Ready to compile into Hi3861.\n");
        return 0;
    }
    printf("PARITY CHECK FAILED!\n");
    return 1;
}
