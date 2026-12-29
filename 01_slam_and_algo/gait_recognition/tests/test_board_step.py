from pathlib import Path
import sys
import unittest

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gait_model.board_step import Trial, calibrate, fit, predict, validation_folds


def trial(subject, weinberg, cadence, actual, role="fit", count=5):
    events = pd.DataFrame({"weinberg_m": [weinberg]*5, "cadence_offset_hz": [cadence]*5})
    return Trial(f"{subject}/{weinberg}", subject, "walk", role, count, actual*count, events, True)


class TestBoardStep(unittest.TestCase):
    def test_fit_keeps_small_steps_and_excludes_held_out_subject(self):
        trials = [trial(s, w, c, 0.06 + 0.8*w + 0.08*c)
                  for s in ("S1", "S2") for w in (0.48, 0.6, 0.73) for c in (-0.6, 0.6)]
        for train, test in validation_folds(trials):
            self.assertFalse({t.subject for t in train} & {t.subject for t in test})
            weights = fit(train, 0.001)
            short = predict(np.array([[0.48, -0.6]]), weights)[0]
            self.assertAlmostEqual(short, 0.396, delta=0.005)

    def test_calibration_checks_count_and_scales_prediction(self):
        weights = np.array([0.0, 1.0, 0.0])
        t = trial("S1", 0.5, 0, 0.6, "calibration")
        factor = calibrate([t], weights)
        self.assertAlmostEqual(factor, 1.2)
        self.assertAlmostEqual(predict(t.x, weights, factor).sum(), t.distance)
        with self.assertRaises(ValueError):
            calibrate([trial("S1", 0.5, 0, 0.6, "calibration", count=6)], weights)
        with self.assertRaises(ValueError):
            fit([t, t, t])

    def test_default_allows_small_steps_but_caps_high_amplitudes(self):
        result = predict(np.array([[0.45 * (0.12 * 9.80665)**0.25, -0.8], [0.9, 0.8]]), None)
        self.assertLess(result[0], 0.4)
        self.assertAlmostEqual(result[1], 0.31 + 0.5*0.9 + 0.04*0.8)
