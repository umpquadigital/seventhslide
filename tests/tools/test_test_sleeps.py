"""tools/test_sleeps.py: what a fixed wait is, and the files it fails on."""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

from test_sleeps import problems_in  # noqa: E402

WAIT = "QTest::qWait(30);\n"


class Waits(unittest.TestCase):
    def test_each_form_counts(self):
        for text in ("QTest::qWait(30);",
                     "QTest::qSleep(30);",
                     "QThread::msleep(30);",
                     "std::this_thread::sleep_for(30ms);",
                     "run_events_for(k_quiet_ms);",
                     "settle_while([&] { return busy; });",
                     "wait_until([] { return false; }, 300);",
                     "QTest::qWaitFor([&]() { return clock.elapsed() >= 300; });",
                     "while (clock.elapsed() < scaled(300)) {"):
            with self.subTest(text):
                self.assertEqual(problems_in([("a.cpp", text)], {"a.cpp": (1, "")}), [])

    def test_what_is_no_fixed_wait(self):
        for text in ("QTest::qWait(0);",
                     "wait_until([&] { return done; }, 300);",
                     "wait_until([&] { return clock.elapsed() >= 300 || done; });",
                     "while (clock.elapsed() < 300 && !done) {",
                     "// QTest::qWait(30);",
                     'INFO("QTest::qWait(30)");'):
            with self.subTest(text):
                self.assertEqual(problems_in([("a.cpp", text)], {}), [])


class Problems(unittest.TestCase):
    def test_a_first_wait_fails(self):
        self.assertEqual(problems_in([("a.cpp", WAIT)], {}),
                         ["a.cpp: 1 fixed wait(s); tools/test_sleeps.py gives it 0"])

    def test_a_listed_file_off_its_count_fails(self):
        for waits in (1, 3):
            with self.subTest(waits):
                self.assertEqual(problems_in([("a.cpp", WAIT * waits)], {"a.cpp": (2, "")}),
                                 [f"a.cpp: {waits} fixed wait(s); tools/test_sleeps.py gives it 2"])

    def test_a_listed_file_with_none_leaves_the_list(self):
        [problem] = problems_in([("a.cpp", "")], {"a.cpp": (2, "")})
        self.assertIn("remove it", problem)
