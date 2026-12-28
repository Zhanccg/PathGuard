from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gait_model.inference import OnlineGaitEngine, build_step_navigation_instruction
from gait_model.jy61p_protocol import ImuFrame
from gait_model.step_length import DEFAULT_WEIGHTS, load_weights, predict_length, step_features
from scripts.train_step_length import segment_features, train


class StepSession:
    activity = 0

    def run(self, *_):
        logits = np.zeros((1, 7))
        logits[0, self.activity] = 10
        return logits, [10.0]


class TestStepLength(unittest.TestCase):
    def test_guidance_uses_current_step(self):
        for activity, length, count in [("walk", 0.6, 3), ("short_step", 0.3, 6),
                                         ("walk", 0, 0), ("turn", 0.6, 0)]:
            nav = build_step_navigation_instruction(90, 1.8, length, activity)
            self.assertEqual(nav["estimated_steps"], count)

    def test_same_reference_as_cpp(self):
        x = np.zeros((50, 6))
        x[:, 2] = 1
        x[[0, 40, 49], 2] = [8, 0.8, 1.2]
        def estimate(interval):
            return predict_length(step_features(x, "walk", interval, 50), DEFAULT_WEIGHTS)
        self.assertAlmostEqual(estimate(500), 0.6346486821112509)
        self.assertGreater(estimate(500), estimate(700))
        before = estimate(500)
        x[49, 2] = 1.6
        self.assertGreater(estimate(500), before)
        self.assertEqual(estimate(2000), estimate(1e12))

    def test_event_gating_and_gap(self):
        session = StepSession()
        engine = OnlineGaitEngine(None, np.zeros(6), np.ones(6), onnx_session=session)

        def feed(start, n, activity):
            session.activity = activity
            return [out for i in range(n) for out in engine.push_frame_all(
                ImuFrame(timestamp_ms=start + 20*i, az=1 + 0.2*np.sin(i)))]

        first, idle = feed(0, 55, 0)
        self.assertGreater(first["estimated_step_length_m"], 0)
        self.assertEqual(idle["estimated_step_length_m"], 0)
        for i, activity in enumerate((3, 4, 5)):
            outs = feed(1100 + 400*i, 20, activity)
            self.assertEqual(sum(o["estimated_step_length_m"] for o in outs), 0)
            self.assertEqual(any(o["step_event"] for o in outs), activity == 3)
        feed(2300, 20, 0)
        self.assertEqual(feed(3000, 49, 0), [])
        self.assertTrue(engine.nav_paused)
        after = engine.push_frame(ImuFrame(timestamp_ms=3980, az=1+0.2*np.sin(49)))
        self.assertEqual(after["estimated_step_length_m"], first["estimated_step_length_m"])

    def test_calibration_and_load(self):
        t = np.arange(0, 4000, 20)
        df = pd.DataFrame(dict(timestamp_ms=t, ax=0, ay=0, az=1+0.1*np.sin(t/80),
                               gx=0, gy=0, gz=0, activity="walk", subject_id="S1",
                               session_id="a", step_marker=((t>=1200) & (t%600==0)).astype(int)))
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            model = root / "step_length.json"
            self.assertEqual(load_weights(model), DEFAULT_WEIGHTS)
            (root / "model_meta.json").write_text("{}")
            df.to_csv(root / "a.csv", index=False)
            df.assign(session_id="b").to_csv(root / "b.csv", index=False)
            manifest = root / "distances.csv"
            manifest.write_text("csv_path,distance_m\na.csv,3.5\nb.csv,3.5\n")
            report = train(manifest, root)
            self.assertEqual(report["marked_steps"], 10)
            self.assertLess(report["held_out_session_mae_m"], report["default_session_mae_m"])
            self.assertEqual(load_weights(model), tuple(report["weights"]))
            model.write_text('{"type":"waist_step_v1","weights":[1,NaN,0]}')
            with self.assertWarns(UserWarning):
                self.assertEqual(load_weights(model), DEFAULT_WEIGHTS)
            df.at[5, "step_marker"] = 1
            with self.assertRaises(ValueError):
                segment_features(df, {})
            with self.assertRaises(ValueError):
                segment_features(df.assign(activity="turn"), {})
