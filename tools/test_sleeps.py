#!/usr/bin/env python3
"""Check that the tests wait for what they expect, not for a fixed time.

A fixed wait is slow, and on a busy computer too short: a test waits for the
thing itself (``wait_until``, ``QTest::qWaitFor``, ``QSignalSpy::wait``).
Some waits are fixed on purpose: they give what must not happen the time to,
let time pass that the code under test measures, or let a window settle.
ALLOWED gives each file's count of them, and why. Each counts once, where it
is written:

- ``qWait``, ``qSleep``, ``msleep``, ``sleep_for`` and ``run_events_for``, but
  for 0 ms, and ``settle_while``, which waits for a quarter second of quiet;
- ``wait_until`` and ``qWaitFor`` for what never comes (``return false``) or
  for a clock (``return clock.elapsed() >= 300``);
- a loop on a clock alone, ``while (clock.elapsed() < 300)``.

A file over its count: wait for the thing itself, or, where the time must
pass, raise the count and see that the reason covers it. A file under it:
lower the count.
"""
import re
import sys
from collections.abc import Iterable

from _check import blank, report, source_files, unused

WAIT = re.compile(
    r"\b(?:qWait|qSleep|msleep|sleep_for|run_events_for|settle_while)\s*\((?!\s*0\s*\))"
    r"|\b(?:wait_until|qWaitFor)\s*\(\s*\[[^\]]*\]\s*(?:\(\s*\)\s*)?\{\s*return\s+"
    r"(?:false|\w+\.elapsed\(\)\s*>[^;&|]*);"
    r"|\bwhile\s*\(\s*\w+\.elapsed\(\)\s*<(?![^{;]*[&|])")

UI_SETTLES = "settles after clicks, keys, drags and changes, and a window let draw"

# path -> (fixed waits, why they are fixed)
ALLOWED = {
    "tests/bench_hot_paths.cpp": (6, "run by hand: seven seconds of rounds, and the pace of the calls"),
    "tests/bench_presenter_view.cpp": (1, "run by hand: two seconds of windows left alone"),
    "tests/bench_sync_memory.cpp": (4, "run by hand: the pace of a window's saves, the moment the app quits, and a join watched"),
    "tests/link_test_helpers.hpp": (2, "a file held open on Windows, tried again, and the settle of its computers' links"),
    "tests/other_write.hpp": (1, "a write held on another connection for as long as a test says"),
    "tests/server_test_helpers.hpp": (1, "the settle of a server and its computers"),
    "tests/shutdown_watchdog.cpp": (1, "the watchdog's wait for a test program that does not end"),
    "tests/sync_world.cpp": (3, "the time between a world's events, which is the scenario, a settle of its links, and "
                                "two seconds in which nothing may go on"),
    "tests/test_atomic_file.cpp": (1, "a read that must wait on a file held open on Windows"),
    "tests/test_audio_engine.cpp": (6, "a slow file, a player left alone, and what must read no more"),
    "tests/test_background_image_cache.cpp": (1, "a second request given time to find the decode in flight"),
    "tests/test_bmd_driver.cpp": (1, "a picture painted over black, which a keyed card must never show"),
    "tests/test_destination_format.cpp": (3, "keepalive ticks, which send only with the video on"),
    "tests/test_discovery.cpp": (18, "Reach's forgetting, what it must keep, and what must not be heard, tried or introduced"),
    "tests/test_facade_media.cpp": (1, "the thumbnail warmer's look for a file not there, which changes nothing"),
    "tests/test_facade_playback.cpp": (16, "fades on their way, polls, what must not move or stop, and a thread held"),
    "tests/test_ffmpeg_live_input.cpp": (3, "a rate over a second, an input that blocks, and a slow device list"),
    "tests/test_freeform_files_app.cpp": (1, "a poll of the staged files"),
    "tests/test_library_sync.cpp": (11, "the join's wait while files keep coming, a pause that must hold, and syncs that must not come"),
    "tests/test_link.cpp": (15, "a raw peer's reading, what must not come or be asked for, the link's clocks, settles, and benches"),
    "tests/test_live_sources.cpp": (2, "a source's drawn picture and the preview's turn let pass"),
    "tests/test_media_import.cpp": (3, "a poll for a staging file, and a fourth report that must not come"),
    "tests/test_mixer_plan.cpp": (1, "a sound card's gap between blocks, in which a change takes the lock"),
    "tests/test_ndi_output.cpp": (6, "a real sender's keepalive ticks, and the mixer running on without a stopped one"),
    "tests/test_off_gui.cpp": (1, "a report that must not come back after its pool is done"),
    "tests/test_offscreen_fade.cpp": (1, "ticks holding one video frame, which must change nothing"),
    "tests/test_presenter_view.cpp": (2, "a view at rest, which nothing must wake"),
    "tests/test_programs.cpp": (1, "mixer levels a held library must keep out, with nothing said"),
    "tests/test_release_notes.cpp": (1, "a fetch that must bring no notes"),
    "tests/test_remote_server.cpp": (11, "what must not be sent, closed, drawn or read, and requests held or spaced out"),
    "tests/test_server.cpp": (9, "a server program polled, a pause that must not come, settles, and the moment it is killed at"),
    "tests/test_session_facade.cpp": (1, "time passing before a take, so its new interval is told from the old"),
    "tests/test_session_remote_bridge.cpp": (1, "a search kept for a millisecond, let lapse"),
    "tests/test_shipped_bibles.cpp": (5, "shipped Bibles that must not be taken, or not a second time"),
    "tests/test_signage_auto_send.cpp": (5, "settles of the automatic sender over which nothing must be sent"),
    "tests/test_signage_machine.cpp": (4, "what must not be written, a pairing's hold, a poll, and hidden shots"),
    "tests/test_signage_send.cpp": (5, "a Send that must not play, and a window that must not close"),
    "tests/test_signage_updates.cpp": (10, "the updater's looks, after which nothing must be asked for, installed, kept or said"),
    "tests/test_slide_editor_ui.cpp": (14, UI_SETTLES),
    "tests/test_sync_app.cpp": (31, "the sync's holds, what must not come or end, a slow write, settles, the moment a "
                                    "connection drops, and hidden shots"),
    "tests/test_sync_days.cpp": (2, "the clock's pace: what a day's hours take here"),
    "tests/test_theme_assets.cpp": (1, "a fourth finish that must not come"),
    "tests/test_theme_gallery_view.cpp": (12, UI_SETTLES),
    "tests/test_throttle.cpp": (3, "a call that must not come, and a rate over a second"),
    "tests/test_thumb_caches.cpp": (1, "a slow wake, which a provider that stops must wait out"),
    "tests/test_tool_jobs.cpp": (1, "a report that must not be delivered"),
    "tests/test_two_shows.cpp": (1, "a closed show's mixer, which nothing must read"),
    "tests/test_ui_design_imports.cpp": (10, UI_SETTLES),
    "tests/test_ui_destinations.cpp": (17, UI_SETTLES),
    "tests/test_ui_dock.cpp": (5, "settles after changes, and the time a submenu waits before it closes"),
    "tests/test_ui_far_drags.cpp": (7, UI_SETTLES + ", and a press held before it drags"),
    "tests/test_ui_library_tools.cpp": (9, UI_SETTLES + ", and what must not come yet"),
    "tests/test_ui_loads.cpp": (45, UI_SETTLES + ", and lists that must not scroll"),
    "tests/test_ui_mixer.cpp": (5, UI_SETTLES),
    "tests/test_ui_output_general.cpp": (3, UI_SETTLES),
    "tests/test_ui_programs.cpp": (44, UI_SETTLES),
    "tests/test_ui_selection.cpp": (6, UI_SETTLES),
    "tests/test_ui_shows.cpp": (3, UI_SETTLES),
    "tests/test_ui_song_editor.cpp": (38, UI_SETTLES),
    "tests/test_ui_unified_controls.cpp": (2, UI_SETTLES),
    "tests/test_ui_view_reads.cpp": (11, UI_SETTLES),
    "tests/test_video_player.cpp": (5, "a beat between timed calls, each moment of an opening, a settle, and a failing or destroyed player left alone"),
    "tests/test_video_with_sound.cpp": (4, "play over which picture and sound must stay in step, and the ticks between"),
    "tests/test_webengine.cpp": (5, "what Chromium must not draw or read, and a sound that must hold its level"),
    "tests/ui_shots.cpp": (10, "run by hand: frames let draw before a shot is taken"),
    "tests/ui_test_helpers.hpp": (3, "the settles of click, move_in_steps and drag_with"),
}


def problems_in(files: Iterable[tuple[str, str]], allowed: dict[str, tuple[int, str]]) -> list[str]:
    """Each of ``files`` (path and text) whose fixed waits are not as many as
    ``allowed`` gives it, and each of ``allowed`` that has none."""
    waits = {rel: n for rel, text in files if (n := len(WAIT.findall(blank(text))))}
    problems = []
    for rel, n in waits.items():
        count, _ = allowed.get(rel, (0, ""))
        if n != count:
            problems.append(f"{rel}: {n} fixed wait(s); tools/test_sleeps.py gives it {count}")
    return problems + unused("test_sleeps.py", sorted(set(allowed) - set(waits)))


def main() -> int:
    # The waits themselves are written in test_wait.hpp.
    files = source_files(["tests"], {".cpp", ".hpp"}, skip={"tests/test_wait.hpp"})
    return report("test sleeps", problems_in(files, ALLOWED))


if __name__ == "__main__":
    sys.exit(main())
