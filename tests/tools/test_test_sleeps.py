#!/usr/bin/env python3
"""tools/test_sleeps.py: how long a fixed wait is, and the file it counts in.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

from test_sleeps import SETTLE_MS, after_type, fixed_waits, length, totals  # noqa: E402


def known(**names):
    return lambda name: names.get(name)


class Length(unittest.TestCase):
    def test_numbers(self):
        self.assertEqual(length("50"), 50)
        self.assertEqual(length("1'500"), 1500)
        self.assertEqual(length("2 * 100 + 5"), 205)
        self.assertEqual(length("(700 - 100) / 7"), 85)
        self.assertIsNone(length("100 / 0"))
        self.assertIsNone(length("7 % 2"))

    def test_chrono(self):
        self.assertEqual(length("std::chrono::milliseconds(30)"), 30)
        self.assertEqual(length("std::chrono::milliseconds(\n    40)"), 40)
        self.assertEqual(length("std::chrono::seconds{2}"), 2000)
        self.assertEqual(length("std::chrono::microseconds(5000)"), 5)
        self.assertEqual(length("std::chrono::microseconds(50)"), 1)
        self.assertEqual(length("2s"), 2000)
        self.assertEqual(length("200ms"), 200)

    def test_min_max_and_casts(self):
        self.assertEqual(length("std::min(40, 70)"), 40)
        self.assertEqual(length("std::max<int>(40, 70)"), 70)
        self.assertEqual(length("static_cast<int>(25)"), 25)

    def test_a_scaled_time_as_at_the_usual_speed(self):
        self.assertEqual(length("seventhslide::test::scaled(5000)"), 5000)
        self.assertEqual(length("scaled(k_ms) + 10", known(k_ms=40)), 50)

    def test_the_longer_of_a_choice(self):
        self.assertEqual(length("slow ? 300 : 20"), 300)

    def test_names(self):
        self.assertEqual(length("k_quiet_ms * 2", known(k_quiet_ms=100)), 200)
        self.assertEqual(length("k_quiet_ms", known(k_quiet_ms=100)), 100)
        # A name not known is kept: it may be the parameter of a helper.
        self.assertEqual(length("ms"), "ms")
        self.assertIsNone(length("ms + 1"))
        self.assertIsNone(length("timer.remainingTime()"))


class AfterType(unittest.TestCase):
    def test_declarations(self):
        for before in ("int", "QQuickItem*", "const Item&", "std::vector<Scene>", "\nstatic void"):
            self.assertTrue(after_type(before), before)

    def test_calls(self):
        for before in ("return", "x &&", "a ||", "p->", "", "(", "= ", "{"):
            self.assertFalse(after_type(before), before)


class FixedWaits(unittest.TestCase):
    def waits(self, **files):
        return {name: totals(found) for name, found in fixed_waits(files).items()}

    def test_waits_written_out(self):
        text = (
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    QTest::qWait(30);\n"
            "    std::this_thread::sleep_for(std::chrono::milliseconds(20));\n"
            "    QTest::qWait(later);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (50, 1))

    def test_constants_as_they_stand_where_used(self):
        text = (
            "constexpr int k_ms = 40;\n"
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    QTest::qWait(k_ms);\n"
            "}\n"
            "constexpr int k_ms = 900;\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (40, 0))

    def test_predicate_waits(self):
        text = (
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    wait_until([] { return false; }, 300);\n"
            "    wait_until([&] { return done; }, 300);\n"
            "    settle_while([&] { return busy; });\n"
            "    settle_while([] { return true; }, 120);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (SETTLE_MS + 420, 0))

    def test_a_helper_counts_at_each_call(self):
        text = (
            "void click(QQuickItem* item)\n"
            "{\n"
            "    QTest::qWait(10);\n"
            "}\n"
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    click(a);\n"
            "    click(b);\n"
            "    ui.click(c);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (20, 0))

    def test_a_length_passed_in_counts_at_the_call(self):
        header = (
            "inline void pause(int ms = 15)\n"
            "{\n"
            "    QTest::qWait(ms);\n"
            "}\n"
        )
        text = (
            '#include "helpers.hpp"\n'
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    pause(100);\n"
            "    pause();\n"
            "}\n"
        )
        found = self.waits(**{"helpers.hpp": header, "test_a.cpp": text})
        self.assertEqual(found["test_a.cpp"], (115, 0))
        self.assertEqual(found["helpers.hpp"], (0, 0))

    def test_a_helper_called_with_its_namespace(self):
        header = (
            "namespace helpers {\n"
            "inline void click(QQuickItem* item)\n"
            "{\n"
            "    QTest::qWait(10);\n"
            "}\n"
            "}\n"
        )
        text = (
            '#include "helpers.hpp"\n'
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    helpers::click(a);\n"
            "    seventhslide::helpers::click(b);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"helpers.hpp": header, "test_a.cpp": text})["test_a.cpp"], (20, 0))

    def test_a_helper_through_another_header(self):
        inner = (
            "inline void settle_all(int ms = 20000)\n"
            "{\n"
            "    settle_while([&] { return busy(); }, ms);\n"
            "}\n"
        )
        outer = '#include "inner.hpp"\n'
        text = (
            '#include "outer.hpp"\n'
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    settle_all();\n"
            "}\n"
        )
        found = self.waits(**{"inner.hpp": inner, "outer.hpp": outer, "test_a.cpp": text})
        self.assertEqual(found["test_a.cpp"], (SETTLE_MS, 0))
        self.assertEqual(found["inner.hpp"], (0, 0))

    def test_a_file_calls_its_own_function_of_the_name(self):
        header = (
            "inline void settle()\n"
            "{\n"
            "    QTest::qWait(250);\n"
            "}\n"
        )
        text = (
            '#include "helpers.hpp"\n'
            "struct World\n"
            "{\n"
            "    void settle() { tick(); }\n"
            "    void run() { settle(); }\n"
            "};\n"
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    ::settle();\n"
            "}\n"
        )
        # Only the call that names the namespace is the header's.
        found = self.waits(**{"helpers.hpp": header, "test_a.cpp": text})
        self.assertEqual(found["test_a.cpp"], (250, 0))
        self.assertEqual(found["helpers.hpp"], (0, 0))

    def test_each_wait_on_a_parameter_counts(self):
        text = (
            "void hold(int a, int b)\n"
            "{\n"
            "    QTest::qWait(a);\n"
            "    QTest::qWait(b);\n"
            "}\n"
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    hold(30, 40);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (70, 0))

    def test_a_helper_nobody_calls_counts_where_it_is(self):
        text = (
            "void unused_pause()\n"
            "{\n"
            "    QTest::qWait(70);\n"
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (70, 0))

    def test_comments_and_strings_do_not_count(self):
        text = (
            'TEST_CASE("a", "[x]")\n'
            "{\n"
            "    // QTest::qWait(500);\n"
            '    INFO("QTest::qWait(500)");\n'
            "}\n"
        )
        self.assertEqual(self.waits(**{"test_a.cpp": text})["test_a.cpp"], (0, 0))


if __name__ == "__main__":
    unittest.main()
