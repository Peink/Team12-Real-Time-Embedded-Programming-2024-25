"""Use only synthetic data. No GPIO, actuator, browser or board is accessed."""

import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout, redirect_stderr
from pathlib import Path

from access_report import main, summary

HEADER = "seq,mode,event,at_us,due_us,ok\n"
PROBE = "seq,drive_release_us,unlocked_us,drive_relock_us,locked_us\n"
FIRST = ("1,gpio,grant,0,300000,1\n"
         "1,gpio,release,800,300000,1\n"
         "1,gpio,relock,301010,300000,1\n")
SECOND = ("2,gpio,grant,400000,700000,1\n"
          "2,gpio,release,402000,700000,1\n"
          "2,gpio,relock,701000,700000,1\n")


class AccessReportTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def check(self, trace, *options, probe=None, status=0):
        path = self.root / "access.csv"
        path.write_text(trace, encoding="utf-8")
        args = [str(path), *options]
        if probe is not None:
            external = self.root / "position.csv"
            external.write_text(probe, encoding="utf-8")
            args.extend(["--physical", str(external)])
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = main(args)
        self.assertEqual(code, status, err.getvalue() + out.getvalue())
        if code == 1:
            self.assertFalse(out.getvalue())
            self.assertIn("Invalid measurement", err.getvalue())
            return
        result = json.loads(out.getvalue())
        self.assertEqual(result["passed"], code == 0)
        return result

    def test_nearest_rank(self):
        self.assertEqual(summary(range(200, 0, -1)),
                         dict(n=200, min=1, p95=190, p99=198, max=200))
        self.assertEqual(summary([]), dict(n=0, min=None, p95=None, p99=None, max=None))

    def test_simulation_has_no_physical_result(self):
        trace = (HEADER + FIRST + SECOND).replace("gpio", "simulate")
        result = self.check(trace, "--expected", "2", "--cycles")
        self.assertEqual(result["mode"], "simulate")
        self.assertEqual(result["physical_data"], "not_measured")
        self.assertEqual(result["release_latency_us"]["max"], 2000)
        self.assertEqual(result["cycles"][0]["relock_delta_us"], 1010)
        self.check(trace, probe=PROBE + "1,0,200,301000,305000\n", status=1)

    def test_limits_and_missing_grant(self):
        result = self.check(HEADER + FIRST + SECOND, "--release-ms", "1", "--relock-ms", "1",
                            "--expected", "3", status=3)
        self.assertEqual(result["issues"]["late_release"], [2])
        self.assertEqual(result["issues"]["late_relock"], [1])
        self.assertIn("grant_count_mismatch", result["issues"])
        self.check(HEADER + FIRST + SECOND, "--release-ms", "2", "--relock-ms", "2")

    def test_failed_writes_and_recovery_are_never_a_clean_pass(self):
        trace = (HEADER + "1,gpio,grant,0,300000,1\n"
                 "1,gpio,release,900,300000,0\n"
                 "1,gpio,relock,910,300000,0\n"
                 "1,gpio,relock,1000,300000,1\n")
        result = self.check(trace, status=3)
        self.assertEqual(result["output_failures"], 2)
        self.assertEqual(result["relock_delta_us"]["n"], 0)
        self.assertEqual(result["issues"]["relock_failed"], [1])
        trace = (HEADER + FIRST.replace("301010,300000,1", "301010,300000,0")
                 + "1,gpio,relock,302000,300000,1\n")
        result = self.check(trace, status=3)
        self.assertEqual(result["relock_delta_us"]["max"], 2000)

    def test_expired_release_is_not_a_completed_sample(self):
        trace = HEADER + FIRST.replace("release,800,300000,1", "release,200000,300000,0")
        result = self.check(trace, status=3)
        self.assertEqual(result["issues"]["late_release"], [1])
        self.assertEqual(result["issues"]["release_failed"], [1])
        self.assertEqual(result["release_latency_us"]["n"], 0)

    def test_missing_events(self):
        incomplete = FIRST.splitlines(keepends=True)
        result = self.check(HEADER + incomplete[0] + incomplete[2], status=3)
        self.assertEqual(result["issues"]["missing_release"], [1])
        result = self.check(HEADER + incomplete[0] + incomplete[1], status=3)
        self.assertEqual(result["issues"]["no_successful_relock"], [1])

    def test_stop_is_distinct_from_auto_relock(self):
        stopped = SECOND.replace("relock,701000", "stop,450000")
        result = self.check(HEADER + FIRST + stopped)
        self.assertEqual(result["stop_count"], 1)
        self.assertEqual(result["relock_delta_us"]["n"], 1)
        self.check(HEADER + FIRST.replace("relock,301010", "stop,3000"), status=3)
        result = self.check(HEADER + FIRST.replace("301010", "290000"), status=3)
        self.assertEqual(result["issues"]["early_relock"], [1])

    def test_external_clock_and_physical_limits(self):
        probe = PROBE + "1,9000000,9000400,9300000,9302000\n"
        result = self.check(HEADER + FIRST, probe=probe)
        self.assertEqual(result["physical_data"], "external_csv")
        self.assertEqual(result["unlock_motion_us"]["max"], 400)
        self.assertEqual(result["lock_motion_us"]["max"], 2000)
        result = self.check(HEADER + FIRST + SECOND, "--feedback-ms", "1", probe=probe, status=3)
        self.assertEqual(result["issues"]["late_lock_motion"], [1])
        self.assertEqual(result["issues"]["missing_lock_measurement"], [2])
        result = self.check(HEADER + FIRST, probe=PROBE + "1,9000,,300000,302000\n", status=3)
        self.assertIn("missing_unlock_measurement", result["issues"])

    def test_invalid_external_measurement(self):
        for sample in ("1,0,10,5,20\n", "2,0,1,2,3\n", "1,0,1,2,3\n1,4,5,6,7\n"):
            self.check(HEADER + FIRST, probe=PROBE + sample, status=1)

    def test_malformed_export(self):
        for bad in ("", HEADER, HEADER + SECOND, HEADER + FIRST + FIRST,
                    HEADER + FIRST.replace("release", "grant"),
                    HEADER + FIRST.replace("gpio", "simulate", 1),
                    HEADER + FIRST.replace("301010", "100"),
                    HEADER + FIRST.replace("300000", "0", 1),
                    HEADER + FIRST.replace("800", "-8"),
                    HEADER + FIRST.replace("800", "1.5"),
                    HEADER + FIRST.replace("800", "NaN"),
                    HEADER + FIRST.replace("800", "800,"),
                    HEADER + FIRST.replace("300000,1", "300000,2"),
                    HEADER + FIRST.replace("300000", "400000", 1),
                    HEADER + FIRST + SECOND.replace("700000", "900000")):
            with self.subTest(bad=bad):
                self.check(bad, status=1)

    def test_required_option_pairs_and_positive_values(self):
        for args in (["--feedback-ms", "12"], ["--expected", "0"], ["--release-ms", "-1"]):
            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as result:
                main(["unused.csv", *args])
            self.assertEqual(result.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
