#pragma once

// A small library with something in every list, for the tests that want a
// realistic one rather than the least that works: the UI shots, the view tests
// and the web remote's browser tests. Songs, two services (one tagged), a
// Bible, images in and out of a folder, two videos (one real, one that cannot
// be read), audio files that cannot be read, a folder and two web pages,
// Freeform items and a folder for them.

#include "facade_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>

#include <QtTypes>

#include <cstdint>
#include <string>
#include <string_view>

namespace seventhslide::test {

/// Ids of what the sample library holds, for a test to act on.
struct SampleLibrary {
    std::int64_t first_song = -1;  // "Amazing Grace"; the next id is "Holy Holy Holy"
    qint64 service = -1;           // "Sunday Service", with no tag
    qint64 other_service = -1;     // "Good Friday", tagged "Easter"
    std::int64_t bible = -1;       // "Sample Bible": Psalms 23:1-2, John 3:16-18
    std::int64_t image_folder = -1;  // "Backgrounds": ocean.png, forest.png
    qint64 web_page = -1;          // "Countdown"
    qint64 freeform = -1;          // "Welcome": a text and an ellipse
    qint64 freeform_folder = -1;   // "Announcements", empty
};

/// Fill the library ``facade`` has open, its database and its media folder,
/// with the sample content. "Sunday Service" is the open service; nothing is
/// live.
SampleLibrary fill_sample_library(app::SessionFacade& facade);

/// A facade on the sample library, in the folder ``path``, which goes once
/// the facade has closed; ``lib`` holds the library's ids.
struct SampleFacade : TempDir, DiskFacade {
    SampleFacade() : DiskFacade(path), lib(fill_sample_library(*this)) {}

    const SampleLibrary lib;
};

/// The uid of ``table``'s record ``id`` in the library ``facade`` has open,
/// read with a query of its own. The record must be there.
[[nodiscard]] std::string record_uid(app::SessionFacade& facade, std::string_view table,
                                     std::int64_t id);

/// An output of 1920 by 1080, its id "out-" and its name.
[[nodiscard]] model::OutputConfig make_output(std::string name);

/// "Test Song", in no library: two slides of two lines each, v1 and v2.
[[nodiscard]] model::Song demo_song();

}  // namespace seventhslide::test
