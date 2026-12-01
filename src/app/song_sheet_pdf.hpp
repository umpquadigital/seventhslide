#pragma once

// Song sheets painted as a PDF to print: each song from a new page, its
// title, writers and key at the top, each section under its heading with
// the chords over the words, and its CCLI number and copyright at the foot
// of its last page. A page after a song's first is headed with the song's
// title and the page number. A section is kept on one page where it fits.
//
// What is on a sheet is core's (build/song_sheet.hpp); this lays it out on
// pages and paints it, measuring with the same chord placement the slides
// use. Text is set in Open Sans (from the library's fonts).
//
// Seam: Qt Gui. Any thread: the measurer and its faces lock themselves.

#include <seventhslide/build/song_sheet.hpp>

#include <QPageSize>

#include <functional>
#include <vector>

class QIODevice;

namespace seventhslide::layout {
class QtTextMeasurer;
}

namespace seventhslide::app {

/// The paper a sheet is printed on where this computer is: Letter in the
/// Americas where it is sold (the US, Canada, Mexico...) and the
/// Philippines, else A4.
[[nodiscard]] QPageSize local_paper_size();

/// Paint ``sheets`` as one PDF on ``out`` (open for writing), on ``paper``,
/// the document titled ``title``. ``song_done`` is told after each song how
/// many are done, and stops the painting by returning false. False when the
/// PDF could not be painted or was stopped; what was written is then no PDF.
[[nodiscard]] bool write_song_sheets_pdf(QIODevice& out,
                                         const std::vector<build::SongSheet>& sheets,
                                         layout::QtTextMeasurer& measurer,
                                         const QPageSize& paper,
                                         const QString& title,
                                         const std::function<bool(std::size_t)>& song_done = {});

}  // namespace seventhslide::app
