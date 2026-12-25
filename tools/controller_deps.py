#!/usr/bin/env python3
"""Check that src/app's controllers hold no other controller than they may.

The area controllers share state (OpenLibrary, PreviewResources, a show's
session and setup) and announce changes by signals; a show's ShowConsole
decides what follows within the show, and SessionFacade::wire_controllers what
follows across the library and its shows. A controller that holds another
controller is a dependency ALLOWED below has to name; an entry that matches
nothing fails too. This lists every ``SomethingController&`` or ``*`` a header
in src/app holds or takes, other than its own class's, and fails on any not in
ALLOWED. It knows a controller by that name alone: a class that is one, named
otherwise, is not seen.

SessionFacade, the composition root, and main.cpp make them all, and a
show's ShowEngine and ShowConsole make its own, so they are not checked.
"""
import re
import sys

from _check import blank, report, source_files, unused

# Header -> the controllers it may hold, and why.
ALLOWED = {
    # The use cases that reach across areas by what they are. What plays and
    # what a rundown row carries are made by the library tab that holds it;
    # these two play it and add it.
    "live_controller.hpp": {"LibraryController", "BibleLibraryController",
                            "FreeformLibraryController", "MediaController",
                            "WebLibraryController", "LiveLibraryController"},
    "rundown_controller.hpp": {"LibraryController", "BibleLibraryController",
                               "FreeformLibraryController", "MediaController",
                               "WebLibraryController", "LiveLibraryController"},
    "export_controller.hpp": {"LibraryController", "BibleLibraryController",
                              "FreeformLibraryController", "MediaController"},
    # An import adds to every library a file can hold: Freeform, media,
    # fonts and services.
    "freeform_import_controller.hpp": {"FreeformLibraryController", "MediaController",
                                       "FontController", "LibraryController"},
    "convert_controller.hpp": {"ToolsController", "MediaController"},
    "download_controller.hpp": {"ToolsController", "MediaController"},
    "powerpoint_controller.hpp": {"ToolsController", "MediaController"},
    "output_preview_controller.hpp": {"PlaybackController"},
    "background_theme_copier.hpp": {"MediaController"},
    # The Freeform editor brings a file into the open item's own folder, and
    # opens a schedule entry's copy in the schedule's show.
    "slide_edit_session.hpp": {"ThemeController", "MediaController", "ScheduleController"},
    # A schedule entry's Freeform copy owns its files as an item does, and is
    # designed in its show's themes; the schedule is its show's rundown,
    # which it opens and reloads as its entries change.
    "schedule_controller.hpp": {"FreeformLibraryController", "ThemeController",
                                "RundownController"},
    # A service's first slide, from the rows it reads out of the library.
    "service_thumbs.hpp": {"LibraryController"},
    # The shipped Bibles' calls the sync code makes on the library
    # (set_may_take_shipped, recheck_taking_bibles) are the Bible library's;
    # the library passes them on, as that code is another team's and calls
    # them here.
    "library_controller.hpp": {"BibleLibraryController"},
    # Parts of one area: they are their controller's.
    "media_library.hpp": {"MediaController"},
    "media_importer.hpp": {"MediaController"},
    "sync_admin.hpp": {"SyncController"},
    "signage_pairing.hpp": {"SyncController"},
    "ytdlp_updater.hpp": {"ToolsController"},
    "canvas_rich_edit.hpp": {"FontController"},
    # Items a view binds to the controller it shows.
    "audio_meter_item.hpp": {"MixerController"},
}

SKIPPED = {"session_facade.hpp", "show_engine.hpp", "show_console.hpp"}

HELD = re.compile(r"\b([A-Z]\w*Controller)\s*[&*]")
OWN = re.compile(r"^\s*class\s+(\w+)\b[^;]*$", re.MULTILINE)


def main() -> int:
    problems = []
    used = set()
    for rel, text in source_files(["src/app"], {".hpp"}):
        name = rel.rsplit("/", 1)[-1]
        if name in SKIPPED:
            continue
        text = blank(text, strings=False)
        own = set(OWN.findall(text))
        held = set(HELD.findall(text)) - own
        for controller in sorted(held):
            if controller in ALLOWED.get(name, set()):
                used.add((name, controller))
            else:
                problems.append(f"{rel}: holds {controller}")
    problems += unused("controller_deps.py", [f"{h}: {c}" for h, allowed in ALLOWED.items()
                                              for c in sorted(allowed) if (h, c) not in used])
    return report("controller dependencies", problems)


if __name__ == "__main__":
    sys.exit(main())
