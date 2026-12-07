#!/usr/bin/env python3
"""Check that FFmpeg's log level, error words and owners are set up once.

Every user of FFmpeg (the audio module, the stream module, the app) shares
``seventhslide/audio/ffmpeg.hpp`` (docs/CODING.md, "Audio"): ``quiet_ffmpeg``,
which lowers FFmpeg's log level and keeps a quieter one already set,
``av_error_text``, and a deleter and ``unique_ptr`` for each FFmpeg object.
A second copy of any of them differs sooner or later; two log-level setters
undo each other. This fails, in src/, on ``av_log_set_level(``,
``av_strerror(`` or ``av_make_error_string(`` outside src/audio/ffmpeg.cpp,
and on a deleter of an FFmpeg object (an ``operator()`` taking an ``AV...``,
``Sws...`` or ``Swr...`` pointer, const or not) outside that file and its
header. A lambda or function pointer used as a deleter is not seen.

    python3 tools/ffmpeg_shared.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

SUFFIXES = {".cpp", ".hpp", ".h", ".mm"}
SOURCE = "src/audio/ffmpeg.cpp"
HEADER = "src/audio/include/seventhslide/audio/ffmpeg.hpp"
CALL = re.compile(r"\b(?:av_log_set_level|av_strerror|av_make_error_string)\s*\(")
DELETER = re.compile(r"\boperator\(\)\s*\(\s*(?:const\s+)?(?:AV|Sws|Swr)\w*\s*(?:const\s*)?\*")


def main() -> int:
    problems = []
    for rel, text in source_files(["src"], SUFFIXES):
        code = blank(text)
        lines = text.split("\n")
        found = []
        if rel != SOURCE:
            found += [(m.start(), "audio::quiet_ffmpeg or audio::av_error_text") for m in CALL.finditer(code)]
        if rel not in (HEADER, SOURCE):
            found += [(m.start(), "the owners in seventhslide/audio/ffmpeg.hpp") for m in DELETER.finditer(code)]
        for pos, use in sorted(found):
            n = line_of(text, pos)
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} ({use})")
    return report("ffmpeg shared", problems)


if __name__ == "__main__":
    sys.exit(main())
