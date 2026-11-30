"""Independent analytic checks for the experiment's error/phase measurements."""
import importlib.util
from pathlib import Path
import unittest
import sys

import numpy as np

spec = importlib.util.spec_from_file_location(
    "fp32_analysis", Path(__file__).resolve().parents[1] / "tools/analyze_fp32_experiment.py")
analysis = importlib.util.module_from_spec(spec)
spec.loader.exec_module(analysis)


class AnalysisMetrics(unittest.TestCase):
    def test_known_gain_and_absolute_error(self):
        a = np.array([-2., -1., 0., 1., 2.])
        result = analysis.metric(a, 1.125 * a)
        self.assertAlmostEqual(result["max_abs"], .25)
        self.assertAlmostEqual(result["relative_l2"], .125)
        self.assertAlmostEqual(result["peak_amplitude_change"], .125)
        self.assertAlmostEqual(result["fitted_gain_change"], .125)

    def test_zero_denominators_and_invalid_data(self):
        result = analysis.metric(np.zeros(8), np.zeros(8))
        self.assertEqual(result["relative_l2"], 0)
        self.assertIsNone(result["peak_amplitude_change"])
        result = analysis.metric(np.zeros(8), np.ones(8) * 1e-12, global_peak=1)
        self.assertTrue(np.isfinite(result["guarded_pointwise_max"]))
        for bad in (np.array([]), np.array([np.nan])):
            with self.assertRaises(ValueError):
                analysis.metric(bad, bad)

    def test_known_fractional_delay_and_self_bias(self):
        dt = .001
        t = np.arange(1000) * dt
        def pulse(time):
            return np.sin(2*np.pi*20*time) * np.exp(-((time-.3)/.08)**2)
        a = pulse(t)[None, :]
        self_result = analysis.phase(a, a, dt)
        self.assertEqual(self_result["max_abs_delay_s"], 0)
        self.assertEqual(self_result["max_abs_linearized_delay_s"], 0)
        for delay in (-.0001, .0001):
            b = 1.01*pulse(t-delay)[None, :]
            result = analysis.phase(a, b, dt)
            self.assertAlmostEqual(result["median_delay_s"], delay, delta=2e-6)
            self.assertAlmostEqual(result["phase_deg_at_bin"], -360*20*delay, delta=1e-5)
            self.assertEqual(result["search_edge_receivers"], 0)


if __name__ == "__main__":
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
