#!/usr/bin/env python3
"""Check that the tests wait for what they expect, not for a fixed time.

A fixed wait is slow, and on a busy computer too short: a test waits for the
thing itself (``wait_until``, ``QTest::qWaitFor``, ``QSignalSpy::wait``).
Some waits are fixed on purpose: they give what must not happen the time to,
or let time pass that the code under test measures. Each file's fixed waits,
of any length, add up to exactly the milliseconds ALLOWED gives it, for the
reason given, and those whose length is not known to exactly its count of
them: more is an error, and so is less, so that a wait made shorter or gone
frees no room for another. The browser tests' own rule is
tests/remote_web/README.md's.

A fixed wait is any of:

- ``qWait``, ``qSleep``, ``msleep``, ``sleep_for`` or ``run_events_for``;
- a loop on a clock alone, ``while (timer.elapsed() < 300) { ... }``, that
  neither returns nor breaks;
- a wait for what never comes, ``wait_until([] { return false; }, 300)``,
  or for a clock, ``wait_until([&] { return clock.elapsed() >= 300; })``,
  or ``settle_while([] { return true; }, 300)``;
- any other ``settle_while``, which waits a quarter of a second of quiet
  however soon its condition is met: 250 ms;
- a call of a helper whose fixed wait is as long as one of its arguments
  (``settle(a, b, 1500)``, ``raw.run({&c})``): it counts where the helper is
  called, at that argument or its default;
- a call of a function written at the top of a file (a helper such as
  ``click``, not a member or a lambda) that waits: its waits count at each
  call of it, in its file and in those that include it (directly or through
  another header), and not where they are written.

The waits are added up as they are written, not as they run: one in a loop
counts once.

A length is read where it is written: a number, a ``std::chrono`` duration,
a constant the file or a test header it includes defines (``constexpr int
k_quiet_ms = 2500;``), or sums, products, quotients, ``std::min``,
``std::max``, casts and ``scaled`` (test_wait.hpp, as at the usual speed) of
those, in whole milliseconds rounded up. A length that cannot be read so (a
variable, a value from the test's state) counts as not known, as it may be
long.

    python3 tools/test_sleeps.py           # exit 1 and list each file off its budget
    python3 tools/test_sleeps.py --list    # each fixed wait, and how long
    python3 tools/test_sleeps.py --totals  # each file's waits, as ALLOWED would give them
"""
from __future__ import annotations

import ast
import re
import sys

from _check import ROOT, blank, closing

# What the waits are made of: its waits are its callers'.
HELPERS = "test_wait.hpp"
# What settle_while waits at the least: its quarter of a second of quiet.
SETTLE_MS = 250
# How many helpers deep a wait is charged to their calls.
MAX_DEPTH = 8

# Each file's fixed waits: their ms, how many are not known, and why they are
# fixed.
ALLOWED = {
    "bench_hot_paths.cpp": (7025, 0, "run by hand: seven seconds of rounds, the slowest timed"),
    "bench_presenter_view.cpp": (2000, 0, "run by hand: two seconds of windows left alone"),
    "link_test_helpers.hpp": (50, 0, "a file a virus scanner holds open on Windows, tried again"),
    "server_test_helpers.hpp": (500, 0, "the settles of a church and the server that keeps "
                                         "its library, as they are made (settle_all, 250 ms "
                                         "each)"),
    "shutdown_watchdog.cpp": (0, 1, "the watchdog's wait for a test program that does not end"),
    "signage_machine_test_helpers.hpp": (500, 0, "the settles of the server and the church's computer "
                                                 "as a machine joins (settle_all, 250 ms each)"),
    "sync_world.cpp": (250, 1, "the time between a world's events, which is the scenario, and a "
                               "settle of its links"),
    "test_already_running.cpp": (20, 0, "settles after clicks (the click helper, ui_test_helpers.hpp)"),
    "test_atomic_file.cpp": (50, 0, "a read that must wait on a file held open on Windows"),
    "test_audio_engine.cpp": (1310, 0, "past the half second a player counts the mixer gone after, "
                                       "and FFmpeg left to read a slow file before it is unloaded"),
    "test_background_image_cache.cpp": (50, 0, "a second request given time to find the decode in "
                                               "flight"),
    "test_bmd_driver.cpp": (200, 0, "a picture painted over black given time to reach a keyed "
                            "card, which must never show it"),
    "test_color_picker.cpp": (60, 0, "the picker's clicks, through the click helper"),
    "test_destination_format.cpp": (360, 0, "keepalive ticks that must send nothing new"),
    "test_discovery.cpp": (27500, 0, "Reach's forgetting, on intervals the tests shorten, what must "
                                     "not be heard, tried or introduced, and the settles of its "
                                     "computers' links (settle, settle_all: 250 ms each)"),
    "test_facade_library.cpp": (50, 0, "the shipped Bibles' copy let settle before a count"),
    "test_facade_media.cpp": (500, 0, "the thumbnail warmer's look for a file not there, which "
                                      "changes nothing"),
    "test_facade_playback.cpp": (2650, 0, "a paused clock and a background that must not move or "
                                          "stop, and a thread kept busy on purpose"),
    "test_ffmpeg_live_input.cpp": (1300, 1, "a rate in pictures a second, an input held open while "
                                            "it blocks, and a device list slow to come"),
    "test_freeform_files_app.cpp": (10, 0, "a poll of the staged files"),
    "test_lan.cpp": (1250, 0, "the settles of its computers' links (settle, settle_all: 250 ms each)"),
    "test_library_store.cpp": (750, 0, "the settles of its computers' links (settle: 250 ms each)"),
    "test_library_sync.cpp": (5700, 0, "the join's wait while files keep coming, and a pause that "
                                       "must hold"),
    "test_link.cpp": (75200, 1, "a raw peer reads what comes for a while (RawPeer::run), what must "
                                "not be asked for or come, connections let in, limited and timed out "
                                "on the link's own clock, and the hidden benches, and the settles of "
                                "its computers' links (settle, settle_all: 250 ms each)"),
    "test_live_sources.cpp": (175, 0, "a source's drawn picture and the preview's turn let pass"),
    "test_media_import.cpp": (54, 0, "polls for a staging file, and a cancel let land"),
    "test_mixer_plan.cpp": (1, 0, "a sound card's gap between blocks, in which a change takes the "
                                 "lock"),
    "test_modal_scrim.cpp": (30, 0, "the click helper's settles"),
    "test_ndi_output.cpp": (650, 0, "the keepalive ticks of a real NDI sender, which say nothing"),
    "test_off_gui.cpp": (150, 0, "a report that must not come back after its pool is done"),
    "test_offscreen_fade.cpp": (40, 0, "ticks holding one video frame, which must change nothing"),
    "test_presenter_view.cpp": (300, 0, "ticks over which the view must not draw again"),
    "test_release_notes.cpp": (300, 0, "a fetch that must not start"),
    "test_remote_server.cpp": (13500, 1, "a patch that must not reach another device, a token's two "
                                         "seconds, a close the same PIN must not cause, requests "
                                         "spaced over a connection's time, a socket and a thumbnail "
                                         "kept past it, a request held while another arrives, and "
                                         "one not drawn before its time"),
    "test_server.cpp": (11850, 0, "a starting server polled, and a pause that must not come, and the "
                                  "settles of its computers' links (settle, settle_all: 250 ms each)"),
    "test_server_config.cpp": (1250, 0, "the settles of its computers' links (settle, settle_all: "
                                        "250 ms each)"),
    "test_session_facade.cpp": (300, 0, "time passing before a take, so its new interval is told "
                                        "from the one it replaced"),
    "test_session_remote_bridge.cpp": (20, 0, "a search kept for a millisecond, let lapse"),
    "test_shared_log.cpp": (1500, 0, "the settles of its computers' links (settle, settle_all: 250 "
                                     "ms each)"),
    "test_shipped_bibles.cpp": (650, 0, "a copy of the shipped Bibles that must not be taken, and a "
                                        "second copy that must not begin"),
    "test_signage_auto_send.cpp": (22250, 0, "settles of the automatic sender over which nothing "
                                             "must be sent, and the settles of the server and its "
                                             "computers (settle_all, 250 ms each)"),
    "test_signage_machine.cpp": (4080, 0, "a write that must not come when nothing changed, the "
                                          "settles of the server and its computers (settle_all, 250 "
                                          "ms each), and a pairing computer's asking again until its "
                                          "hold has passed (300 ms)"),
    "test_signage_send.cpp": (5450, 0, "a Send refused, one older and one dated ahead, none of which "
                                       "must play, and the settles of the server and its computers "
                                       "(settle_all, 250 ms each)"),
    "test_signage_updates.cpp": (1500, 0, "updates over which nothing must be sent, asked for or "
                                          "installed"),
    "test_slide_editor_ui.cpp": (940, 0, "settles after clicks, keys and drags, its own and the "
                                         "click and drag helpers' (ui_test_helpers.hpp), and a "
                                         "window let draw"),
    "test_sync_app.cpp": (37450, 0, "the holds and pauses the sync waits out, an edit nothing says "
                                    "was seen, what is refused without a word, a Sync Now that must "
                                    "not end yet, the window let draw, and the hidden screenshots, "
                                    "and the settles of its computers' links (settle, settle_all: "
                                    "250 ms each)"),
    "test_theme_assets.cpp": (20, 0, "a fourth finish that must not come"),
    "test_theme_gallery_view.cpp": (480, 0, "settles after clicks, keys and drags, its own and the "
                                            "click and drag helpers' (ui_test_helpers.hpp), and a "
                                            "window let draw"),
    "test_throttle.cpp": (1250, 0, "a call that must not come, and a rate over a second"),
    "test_tool_jobs.cpp": (50, 0, "a report that must not be delivered"),
    "test_two_shows.cpp": (60, 0, "a closed show's mixer, which nothing must read"),
    "test_ui_design_imports.cpp": (340, 0, "settles after clicks, keys and drags, its own and the "
                                           "click and drag helpers' (ui_test_helpers.hpp), and a "
                                           "window let draw"),
    "test_ui_destinations.cpp": (930, 0, "settles after clicks, keys and drags, its own and the "
                                         "click and drag helpers' (ui_test_helpers.hpp), and a "
                                         "window let draw"),
    "test_ui_dock.cpp": (1150, 0, "settles after clicks, keys and drags, its own and the click and "
                                  "drag helpers' (ui_test_helpers.hpp), a window let draw, and the "
                                  "time a submenu waits before it closes"),
    "test_ui_far_drags.cpp": (1230, 0, "settles after clicks, keys and drags, its own and the click "
                                       "and drag helpers' (ui_test_helpers.hpp), and a window let "
                                       "draw"),
    "test_ui_gallery_size.cpp": (110, 0, "settles after clicks and drags, the click and drag "
                                         "helpers' (ui_test_helpers.hpp)"),
    "test_ui_keyboard.cpp": (120, 0, "the click helper's settles"),
    "test_ui_library_tools.cpp": (1080, 0, "settles after clicks, keys and drags, its own and the "
                                          "click and drag helpers' (ui_test_helpers.hpp), and a "
                                          "window let draw"),
    "test_ui_list_inserts.cpp": (30, 0, "settles after a drag, the drag helper's "
                                        "(ui_test_helpers.hpp)"),
    "test_ui_loads.cpp": (2430, 0, "settles after clicks, keys and drags, its own and the click and "
                                   "drag helpers' (ui_test_helpers.hpp), and a window let draw"),
    "test_ui_mixer.cpp": (470, 0, "settles after clicks, keys and drags, its own and the click and "
                                  "drag helpers' (ui_test_helpers.hpp), and a window let draw"),
    "test_ui_output_general.cpp": (110, 0, "settles after clicks, keys and drags, its own and the "
                                           "click and drag helpers' (ui_test_helpers.hpp), and a "
                                           "window let draw"),
    "test_ui_programs.cpp": (1610, 0, "settles after clicks, keys and drags, its own and the click "
                                      "and drag helpers' (ui_test_helpers.hpp), and a window let "
                                      "draw"),
    "test_ui_selection.cpp": (1160, 0, "settles after clicks, keys and drags, its own and the click "
                                       "and drag helpers' (ui_test_helpers.hpp), and a window let "
                                       "draw"),
    "test_ui_shows.cpp": (150, 0, "settles after clicks, keys and drags, its own and the click and "
                                  "drag helpers' (ui_test_helpers.hpp), and a window let draw"),
    "test_ui_song_editor.cpp": (1630, 0, "settles after clicks, keys and drags, its own and the "
                                         "click and drag helpers' (ui_test_helpers.hpp), and a "
                                         "window let draw"),
    "test_ui_stack_drop.cpp": (650, 0, "settles after clicks, keys and drags, its own and the click "
                                       "and drag helpers' (ui_test_helpers.hpp), and a window let "
                                       "draw"),
    "test_ui_timers.cpp": (210, 0, "settles after clicks (the click helper's, "
                                   "ui_test_helpers.hpp)"),
    "test_ui_unified_controls.cpp": (170, 0, "settles after clicks, keys and drags, its own and the "
                                             "click and drag helpers' (ui_test_helpers.hpp), and a "
                                             "window let draw"),
    "test_ui_view_reads.cpp": (1160, 0, "settles after clicks, keys and drags, its own and the click "
                                        "and drag helpers' (ui_test_helpers.hpp), and a window let "
                                        "draw"),
    "test_video_player.cpp": (460, 0, "a beat between a playing video's timed calls, a settle, and the "
                                     "moment a failing or a destroyed player is left alone"),
    "test_video_with_sound.cpp": (6099, 0, "a second of play after each settling, over which the "
                                           "picture must stay in step with its sound, and the "
                                           "ticks of a sound waiting for its picture"),
    "test_webengine.cpp": (3060, 0, "what Chromium must not draw over the page, and a page read on "
                                    "demand that must not be read meanwhile, in the hidden tests "
                                    "CI's webengine job runs"),
    "ui_shots.cpp": (730, 0, "run by hand: frames let draw before a shot is taken"),
}

CALLS = re.compile(r"\b(qWait|qSleep|msleep|sleep_for|run_events_for)\s*\(")
LOOPS = re.compile(r"\bwhile\s*\(\s*\w+\.elapsed\(\)\s*<\s*([\w:']+)\s*\)\s*\{")
PREDICATE_WAITS = re.compile(r"\b(wait_until|qWaitFor|settle_while)\s*\(")
NEVER = {"wait_until": "false", "qWaitFor": "false", "settle_while": "true"}
CLOCK = re.compile(r"^return\s+\w+\.elapsed\(\)\s*>=?\s*(.+?)\s*;?$")
LAMBDA = re.compile(r"^\[[^\]]*\]\s*(?:\(\s*\))?\s*(?:mutable\s*)?\{(.*)\}$", re.S)
NOT_FUNCTIONS = {"if", "while", "for", "switch", "catch", "return", "sizeof",
                 "SECTION", "DYNAMIC_SECTION", "GIVEN", "WHEN", "THEN", "AND_GIVEN", "AND_WHEN",
                 "AND_THEN"}
# What a test case's body is in: a wait there is the test's own.
TEST_CASES = {"TEST_CASE", "TEST_CASE_METHOD", "TEMPLATE_TEST_CASE", "TEMPLATE_TEST_CASE_METHOD",
              "TEMPLATE_PRODUCT_TEST_CASE", "TEMPLATE_LIST_TEST_CASE", "SCENARIO", "BENCHMARK"}


def arguments(text: str, open_paren: int) -> list[str]:
    """The arguments of the call whose ``(`` is at ``open_paren``."""
    end = closing(text, open_paren)
    args, depth, start = [], 0, open_paren + 1
    for k in range(open_paren + 1, end):
        if text[k] in "([{":
            depth += 1
        elif text[k] in ")]}":
            depth -= 1
        elif text[k] == "," and depth == 0:
            args.append(text[start:k].strip())
            start = k + 1
    last = text[start:end].strip()
    if last or args:
        args.append(last)
    return args


class Constants:
    """The integer and duration constants a file defines (``constexpr int
    k_quiet_ms = 2500;``), in ms, and those of the test headers it includes."""

    DEFINITION = re.compile(
        r"\b(?:static\s+)?(?:constexpr|const)\s+(?:static\s+)?"
        r"(int|unsigned|long|qint64|std::int64_t|auto|(?:std::chrono::)?(?:milliseconds|seconds))\s+"
        r"(\w+)\s*(?:=\s*([^;{}]+?)|\{([^;{}]+)\})\s*;")

    def __init__(self, text: str, included: list["Constants"] = ()):
        # Each name's definitions in order: (where, ms or None).
        self.defined: dict[str, list[tuple[int, int | None]]] = {}
        self.included = list(included)
        for m in self.DEFINITION.finditer(text):
            kind, name, value = m.group(1), m.group(2), m.group(3) or m.group(4)
            ms = length(value, lambda n, at=m.start(): self.value(n, at))
            if isinstance(ms, int) and kind.endswith("seconds") and not kind.endswith("milliseconds"):
                ms *= 1000
            self.defined.setdefault(name, []).append((m.start(), ms if isinstance(ms, int) else None))

    def value(self, name: str, at: int) -> int | None:
        """``name`` in ms as it stands at ``at``: its last definition before
        there, or its first after (a class's constant); an included one's."""
        found = self.defined.get(name)
        if found:
            before = [ms for where, ms in found if where < at]
            return before[-1] if before else found[0][1]
        for other in self.included:
            ms = other.value(name, -1)
            if ms is not None:
                return ms
        return None


def evaluate(expr: str, value) -> int | None:
    """``expr``, C++ arithmetic on numbers and names (``value`` gives a name
    in ms, or None), in ms; None when any part is not known."""
    expr = re.sub(r"(?<=\d)'(?=\d)", "", expr)
    expr = re.sub(r"\bstatic_cast<[^<>]*>", "", expr)
    # A time made longer for a slower build (test_wait.hpp), as it is in one
    # at the usual speed.
    expr = re.sub(r"(?<![\w:])(?:\w+::)*scaled\s*\(", "(", expr)
    expr = re.sub(r"\bstd::(min|max)\s*(?:<[^<>]*>)?", r"\1", expr)
    expr = re.sub(r"\b(\d+)\s*ms\b", r"\1", expr)
    expr = re.sub(r"\b(\d+)\s*s\b", r"(\1 * 1000)", expr)
    expr = re.sub(r"\b(\d+)[uUlL]+\b", r"\1", expr)
    try:
        tree = ast.parse(expr.strip(), mode="eval")
    except SyntaxError:
        return None

    def walk(node) -> int | None:
        if isinstance(node, ast.Expression):
            return walk(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, int):
            return node.value
        if isinstance(node, ast.Name):
            return value(node.id)
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
            v = walk(node.operand)
            return None if v is None else -v
        if isinstance(node, ast.BinOp):
            a, b = walk(node.left), walk(node.right)
            if a is None or b is None:
                return None
            if isinstance(node.op, ast.Add):
                return a + b
            if isinstance(node.op, ast.Sub):
                return a - b
            if isinstance(node.op, ast.Mult):
                return a * b
            if isinstance(node.op, (ast.Div, ast.FloorDiv)) and b:
                return a // b
            return None
        if (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
                and node.func.id in ("min", "max") and node.args and not node.keywords):
            args = [walk(a) for a in node.args]
            if any(a is None for a in args):
                return None
            return min(args) if node.func.id == "min" else max(args)
        return None

    return walk(tree)


def length(expr: str, value=lambda name: None) -> int | str | None:
    """``expr`` in ms; its name when it is one that ``value`` does not know
    (a parameter, perhaps); None when it is not known."""
    expr = expr.strip()
    m = re.fullmatch(r"(?:std::chrono::)?(microseconds|milliseconds|seconds)\s*[({](.+)[)}]", expr, re.S)
    if m:
        n = evaluate(m.group(2), value)
        if n is None:
            return None
        return {"microseconds": -(-n // 1000), "milliseconds": n, "seconds": n * 1000}[m.group(1)]
    if re.fullmatch(r"[A-Za-z_]\w*", expr):
        known = value(expr)
        return expr if known is None else known
    m = re.fullmatch(r"[^?]+\?([^:]+):(.+)", expr)
    if m:
        a, b = length(m.group(1), value), length(m.group(2), value)
        if isinstance(a, int) and isinstance(b, int):
            return max(a, b)
        return None
    return evaluate(expr, value)


def enclosing(text: str, at: int):
    """The functions and lambdas around ``at``, innermost first: for each,
    its name, its head (what comes before its ``{``), where its ``(`` is in
    the head and where the head starts. A lambda counts only when it is
    given a name (``auto f = [&](int ms) {``)."""
    depth = 0
    for k in range(at, -1, -1):
        if text[k] == "}":
            depth += 1
        elif text[k] == "{":
            if depth:
                depth -= 1
                continue
            head_start = max(0, k - 400)
            head = text[head_start:k].rstrip()
            head = re.sub(r"(?:->\s*[\w:<>,\s]+?\s*)?(?:\b(?:const|noexcept|override|mutable)\b\s*)*$", "",
                          head).rstrip()
            if not head.endswith(")"):
                continue
            # The ( that matches the last ).
            open_paren, level = 0, 0
            for j in range(len(head) - 1, -1, -1):
                if head[j] == ")":
                    level += 1
                elif head[j] == "(":
                    level -= 1
                    if level == 0:
                        open_paren = j
                        break
            before = head[:open_paren].rstrip()
            m = re.search(r"(\w+)$", before)
            if m and m.group(1) not in NOT_FUNCTIONS:
                yield m.group(1), head, open_paren, head_start + m.start(1)
                continue
            m = re.search(r"\b(\w+)\s*=\s*\[[^\]]*\]$", before)
            if m:
                yield m.group(1), head, open_paren, head_start + m.start(1)


def enclosing_parameter(text: str, at: int, name: str):
    """The function or lambda around ``at`` that takes ``name``: its name,
    the parameter's index and its default (None for none); None when none
    does."""
    for fn, head, open_paren, _ in enclosing(text, at):
        for index, param in enumerate(arguments(head, open_paren)):
            p = re.fullmatch(r"(?:const\s+)?(?:int|qint64|std::chrono::milliseconds)\s+(\w+)(?:\s*=\s*(.+))?",
                             param)
            if p and p.group(1) == name:
                return fn, index, p.group(2)
    return None


def enclosing_helper(text: str, at: int) -> str | None:
    """The function written at the top of the file (not a member, a lambda
    or a test case) that ``at`` is in, by name; None when it is in none."""
    for fn, _, _, where in enclosing(text, at):
        if fn in TEST_CASES:
            return None
        line_start = text.rfind("\n", 0, where) + 1
        if not text[line_start:line_start + 1].isspace():
            return fn
    return None


def waits(text: str, value) -> list[tuple[int, int | str | None]]:
    """Each fixed wait in ``text`` (blanked): where, and how long; ``value``
    gives a constant's length where the wait is."""
    found = []

    def at(pos):
        return lambda name: value(name, pos)

    for m in CALLS.finditer(text):
        args = arguments(text, m.end() - 1)
        found.append((m.start(), length(args[0], at(m.start())) if args else None))
    for m in LOOPS.finditer(text):
        body = text[m.end() - 1:closing(text, m.end() - 1)]
        if not re.search(r"\b(?:return|break)\b", body):
            found.append((m.start(), length(m.group(1), at(m.start()))))
    for m in PREDICATE_WAITS.finditer(text):
        args = arguments(text, m.end() - 1)
        if not args:
            continue
        lam = LAMBDA.match(args[0])
        body = " ".join(lam.group(1).split()) if lam else None
        timeout = length(args[1], at(m.start())) if len(args) > 1 else 20000
        if body in (f"return {NEVER[m.group(1)]};", f"return {NEVER[m.group(1)]}"):
            found.append((m.start(), timeout))
        elif m.group(1) == "settle_while":
            found.append((m.start(), SETTLE_MS))
        elif body is not None:
            clock = CLOCK.match(body)
            if clock:
                found.append((m.start(), length(clock.group(1), at(m.start()))))
    return found


def reach(files: dict[str, str]) -> dict[str, set[str]]:
    """The test headers each file includes, and those they include."""
    direct = {name: {h for h in re.findall(r'#include\s+"([\w.]+\.hpp)"', text) if h in files and h != name}
              for name, text in files.items()}
    out: dict[str, set[str]] = {}
    for name in files:
        seen, todo = set(), list(direct[name])
        while todo:
            h = todo.pop()
            if h not in seen:
                seen.add(h)
                todo.extend(direct[h])
        out[name] = seen
    return out


def constants(files: dict[str, str], blanked: dict[str, str]) -> dict[str, Constants]:
    """Each file's constants, with those of the test headers it includes."""
    made: dict[str, Constants] = {}

    def of(name: str, seen: frozenset = frozenset()) -> Constants:
        if name not in made:
            heads = [h for h in re.findall(r'#include\s+"([\w.]+\.hpp)"', files[name])
                     if h in blanked and h not in seen and h != name]
            made[name] = Constants(blanked[name], [of(h, seen | {name}) for h in heads])
        return made[name]

    for name in blanked:
        of(name)
    return made


def fixed_waits(files: dict[str, str]) -> dict[str, list[tuple[int, int | None]]]:
    """Each file's fixed waits, of ``files`` (by name, their text): the line
    of each, and its length in ms (None: not known). A wait in a function
    written at a file's top level counts at each call of it instead."""
    blanked = {name: blank(text) for name, text in files.items() if name != HELPERS}
    consts = constants(files, blanked)
    reached = reach(files)
    out: dict[str, list[tuple[int, int | None]]] = {name: [] for name in blanked}
    # Each wait, and the calls it is charged to: how many helpers deep, so a
    # helper that calls itself ends.
    todo = [(name, at, ms, 0) for name, text in blanked.items()
            for at, ms in waits(text, consts[name].value)]
    while todo:
        name, at, ms, depth = todo.pop()
        if isinstance(ms, str):
            around = enclosing_parameter(blanked[name], at, ms)
            if around and depth < MAX_DEPTH:
                fn, index, default = around
                todo.extend((where, site, wait, depth + 1) for where, site, wait
                            in calls(blanked, consts, reached, name, fn, index, default))
                continue
            ms = None
        helper = enclosing_helper(blanked[name], at)
        if helper and depth < MAX_DEPTH:
            sites = list(calls(blanked, consts, reached, name, helper))
            if sites:
                todo.extend((where, site, ms, depth + 1) for where, site, _ in sites)
                continue
        out[name].append((blanked[name].count("\n", 0, at) + 1, ms))
    return {name: sorted(found, key=lambda w: (w[0], -1 if w[1] is None else w[1]))
            for name, found in out.items()}


def after_type(before: str) -> bool:
    """Whether a name after ``before`` is declared, not called: after a type
    (``int``, ``Item*``, ``std::vector<Scene>``), not after an operator or a
    keyword (``return``, ``&&``, ``->``)."""
    before = before.rstrip()
    if before.endswith(("->", "&&", "||")):
        return False
    if before.endswith(("*", "&", ">")):
        return True
    word = re.search(r"(\w+)$", before)
    return bool(word) and word.group(1) not in ("return", "else", "co_return", "throw", "case")


def calls(blanked: dict[str, str], consts: dict[str, Constants], reached: dict[str, set[str]], where: str,
          fn: str, index: int | None = None, default: str | None = None):
    """The calls of helper ``fn`` (in ``where``), by its name alone or with
    its namespace: in that file, and in those that include it when it is a
    header, directly or through another header. With ``index``, each as a
    wait as long as that argument (or ``default``); without, of no length
    (the helper's own waits are charged to it). A call of a member of the
    same name (``x.fn(``) is another function's, unless ``index`` is given,
    and so is a call in a file with a function of that name of its own,
    unless it names the namespace."""
    pattern = re.compile(r"(?<![\w:])(?:\w*::)*" + re.escape(fn) + r"\s*\(")
    for name, text in blanked.items():
        if name != where and where not in reached[name]:
            continue
        found = list(pattern.finditer(text))
        own = name != where and any(after_type(text[:m.start()]) for m in found)
        for m in found:
            if after_type(text[:m.start()]):
                continue  # its definition or declaration
            if own and "::" not in m.group(0):
                continue
            if index is None:
                if re.search(r"(?:\.|->)\s*$", text[:m.start()]):
                    continue
                yield name, m.start(), None
                continue
            args = arguments(text, m.end() - 1)
            given = args[index] if index < len(args) else default
            value = consts[name].value
            yield name, m.start(), (length(given, lambda n, pos=m.start(): value(n, pos))
                                    if given is not None else None)


def totals(found: list[tuple[int, int | None]]) -> tuple[int, int]:
    """Waits' milliseconds, and how many are not known."""
    return sum(ms for _, ms in found if ms is not None), sum(1 for _, ms in found if ms is None)


def main() -> int:
    files = {path.name: path.read_text(encoding="utf-8") for path in sorted((ROOT / "tests").glob("*.[ch]pp"))}
    failed = False
    for name, found in sorted(fixed_waits(files).items()):
        ms, unknown = totals(found)
        if "--list" in sys.argv:
            for line, wait in found:
                print(f"tests/{name}:{line}: {'?' if wait is None else wait} ms")
            continue
        if "--totals" in sys.argv:
            if ms or unknown:
                print(f'    "{name}": ({ms}, {unknown}, ""),')
            continue
        allowed_ms, allowed_unknown, _ = ALLOWED.get(name, (0, 0, ""))
        if (ms, unknown) != (allowed_ms, allowed_unknown):
            failed = True
            print(f"tests/{name}: {ms} ms of fixed waits and {unknown} not known; "
                  f"ALLOWED gives {allowed_ms} ms and {allowed_unknown}")
    for name in sorted(set(ALLOWED) - set(files)):
        failed = True
        print(f"tests/{name} is allowed fixed waits, and is not there")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
