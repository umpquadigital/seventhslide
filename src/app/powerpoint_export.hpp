#pragma once

// A PowerPoint presentation's slides as pictures, made by the PowerPoint
// installed on this computer. SeventhSlide reads nothing of the presentation
// itself: PowerPoint opens it and draws each slide, so a slide looks as it
// does there, and nothing of what it does (builds, transitions, video, notes)
// comes with it.
//
// Windows only: PowerShell drives PowerPoint through COM, and each slide
// shown in a slide show (hidden ones are left out) is exported as a PNG of
// its own shape, as large as fits ``k_slide_box_width`` by
// ``k_slide_box_height``. Elsewhere there is no PowerPoint to drive this way,
// and nothing is offered.
//
// The job writes ``<n>.png`` for slide n into a folder of the caller's, and
// prints ``SSSLIDE <i> <count>`` as it passes each slide. Stopped (its stdin
// closed), it ends after the slide it is on, closing the presentation and
// PowerPoint as it would on finishing.
//
// Seam: Qt Core, and on Windows the system's PowerShell and PowerPoint.

#include "tool_jobs.hpp"

#include <QString>

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::app::powerpoint {

/// The tool name its jobs run under: one export at a time.
inline constexpr std::string_view k_tool = "powerpoint";

/// The box a slide's picture fits, in pixels.
inline constexpr int k_slide_box_width = 1920;
inline constexpr int k_slide_box_height = 1080;

/// PowerPoint is installed here, so it can be asked for slides.
[[nodiscard]] bool installed();

/// The file name patterns a presentation is chosen by, for a file dialog
/// filter: ``"*.pptx *.ppt ..."``.
[[nodiscard]] QString file_patterns();

/// The job that has PowerPoint write ``source``'s slides into ``out_dir``
/// (which exists), titled ``display`` in the list of jobs; its progress is
/// read with ``progress_of``. Nullopt where there is no PowerPoint to ask.
[[nodiscard]] std::optional<ToolJobSpec> export_job(const std::filesystem::path& source,
                                                    const std::filesystem::path& out_dir,
                                                    std::string_view display);

/// How far an export job is, from one line it printed on stdout:
/// ``SSSLIDE <i> <n>``.
[[nodiscard]] std::optional<double> progress_of(std::string_view line);

/// Why an export job failed, for the operator, from what it printed on
/// stderr (which is logged, not shown).
[[nodiscard]] QString failure_text(std::string_view stderr_tail);

/// Slide n's picture: its number and where it is.
struct SlidePicture {
    int number = 0;
    std::filesystem::path path;
};

/// The slides a finished job left in ``out_dir``, in slide order: each
/// ``<n>.png``, n from 1, and nothing else there.
[[nodiscard]] std::vector<SlidePicture> slide_pictures(const std::filesystem::path& out_dir);

}  // namespace seventhslide::app::powerpoint
