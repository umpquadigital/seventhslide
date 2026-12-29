// Freeform files (core/exchange): the manifest and rundown, which outputs a
// file's decks may land on, what a document becomes on the way in, and a
// file written and opened again.

#include "test_temp_dir.hpp"
#include "file_test_helpers.hpp"
#include "scene_object_helpers.hpp"

#include <seventhslide/exchange/adapt.hpp>
#include <seventhslide/exchange/bundle.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/limits.hpp>
#include <seventhslide/util/zip_reader.hpp>
#include <seventhslide/util/zip_writer.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace ex = seventhslide::exchange;
namespace ff = seventhslide::freeform;
using seventhslide::canvas::MediaRefKind;
using seventhslide::geom::CanvasSize;
using seventhslide::model::ContentKind;
using seventhslide::test::read_file;
using seventhslide::test::write_file;

namespace {

const std::string k_sha_a(64, 'a');

/// A zip at ``path`` of ``entries``, each a name and its bytes.
void write_zip(const fs::path& path, const std::vector<std::pair<std::string_view, std::string>>& entries)
{
    std::ostringstream out(std::ios::binary);
    seventhslide::util::ZipWriter zip(out, {});
    for (const auto& [name, bytes] : entries) {
        REQUIRE(zip.add(name, bytes));
    }
    REQUIRE(zip.finish());
    write_file(path, out.str());
}

[[nodiscard]] ex::Manifest sample_manifest()
{
    return {
        .freeform_schema_version = ff::k_schema_version,
        .made_by = "SeventhSlide test",
        .made_at = "2026-11-26T12:00:00Z",
        .source_library = "lib-1",
        .outputs = {{"main", "Main", {1920, 1080}}, {"stage", "Stage", {1024, 768}}},
        .folders = {{"f1", "Easter", ""}, {"f2", "Sunday", "f1"}},
        .items = {{"items/0001.json", "previews/0001.png", "Welcome", "f2", {"easter"}},
                  {"items/0002.json", "", "Notices", "", {}}},
        .media = {{"media/" + k_sha_a + ".jpg", MediaRefKind::Picture, "Sunrise", 10, k_sha_a}},
        .fonts = {{"fonts/" + k_sha_a + ".ttf", "Lato", "Bold", true, false, 20, k_sha_a}},
        .media_not_included = {"Gone.jpg"},
        .fonts_not_included = {"Gotham"},
        .has_rundown = true,
    };
}

/// A manifest of one item and nothing else.
[[nodiscard]] ex::Manifest plain_manifest()
{
    return {.freeform_schema_version = ff::k_schema_version,
            .items = {{"items/0001.json", "", "Welcome", "", {}}}};
}

/// ``j`` with ``value`` at ``pointer``, where it has something already.
[[nodiscard]] nlohmann::json with(nlohmann::json j, const char* pointer, nlohmann::json value)
{
    j.at(nlohmann::json::json_pointer(pointer)) = std::move(value);
    return j;
}

/// A document with a deck per id, each with a picture at (100, 100, 400, 200).
[[nodiscard]] ff::Document sample_document(const std::vector<std::string>& outputs, const std::string& picture)
{
    auto doc = ff::make_document("Welcome", outputs);
    for (auto& deck : doc.decks) {
        auto image = seventhslide::test::placed<ff::Object>(ff::ObjectType::Image, 100, 100, 400, 200);
        image.filename = picture;
        deck.slides.front().objects.push_back(image);
    }
    return doc;
}

}  // namespace

TEST_CASE("A manifest reads back as it was written", "[freeform-files]")
{
    const auto m = sample_manifest();
    std::string refusal;
    const auto back = ex::read_manifest(ex::to_json(m), refusal);
    REQUIRE(back);
    CHECK(refusal.empty());
    CHECK(*back == m);
}

TEST_CASE("A manifest out of shape is refused in words for people", "[freeform-files]")
{
    const auto good = ex::to_json(sample_manifest());
    const auto refused = [](nlohmann::json j) {
        std::string refusal;
        const bool ok = ex::read_manifest(j, refusal).has_value();
        if (!ok) {
            CHECK_FALSE(refusal.empty());
        }
        return !ok;
    };
    CHECK_FALSE(refused(good));
    auto more = good;  // a key this build does not know
    more["fonts"][0]["variable"] = true;
    CHECK_FALSE(refused(more));

    const auto newer = with(good, "/format_version", ex::k_bundle_format_version + 1);
    std::string why;
    CHECK_FALSE(ex::read_manifest(newer, why));
    CHECK(why.find("newer") != std::string::npos);

    CHECK(refused(with(good, "/format", "something.else")));
    CHECK(refused(with(good, "/items/0/entry", "items/../../etc/passwd")));
    CHECK(refused(with(good, "/media/0/entry", "fonts/" + k_sha_a + ".jpg")));
    CHECK(refused(with(good, "/items/1/entry", "items/0001.json")));  // the first item's
    CHECK(refused(with(good, "/folders/0/parent", "f2")));            // f2 is in f1
    CHECK(refused(with(good, "/items/0/folder", "f9")));
    CHECK(refused(with(good, "/media/0/sha256", "not a hash")));
    CHECK(refused(with(good, "/media/0/kind", "audio")));
    CHECK(refused(with(good, "/outputs/0/width", 0)));
    CHECK(refused(with(good, "/outputs/0/width", (std::int64_t{1} << 32) + 1920)));  // not 1920
    CHECK(refused(with(good, "/items/0/name", 7)));
}

TEST_CASE("Entry names are ours alone", "[freeform-files]")
{
    CHECK(ex::item_entry(3) == "items/0003.json");
    CHECK(ex::preview_entry(12) == "previews/0012.png");
    CHECK(ex::media_entry(k_sha_a, ".JPG") == "media/" + k_sha_a + ".jpg");
    CHECK(ex::is_entry_in("media/abc.jpg", ex::k_media_dir));
    CHECK_FALSE(ex::is_entry_in("media/", ex::k_media_dir));
    CHECK_FALSE(ex::is_entry_in("media/.hidden", ex::k_media_dir));
    CHECK_FALSE(ex::is_entry_in("media/a/b.jpg", ex::k_media_dir));
    CHECK_FALSE(ex::is_entry_in("media/..", ex::k_media_dir));
    CHECK(ex::is_package_file("Media/04 Notices/01 Bake sale.jpg"));
    CHECK_FALSE(ex::is_package_file("Media/../x.jpg"));
    CHECK_FALSE(ex::is_package_file("Media//x.jpg"));
    CHECK_FALSE(ex::is_package_file("Media\\x.jpg"));
    CHECK_FALSE(ex::is_package_file("other/x.jpg"));
    CHECK(ex::bundle_extension_for(1, false) == ".ssff");
    CHECK(ex::bundle_extension_for(1, true) == ".ssfb");
    CHECK(ex::bundle_extension_for(2, false) == ".ssfb");
}

TEST_CASE("A rundown of every kind of row reads back as it was written", "[freeform-files]")
{
    using seventhslide::model::Display;
    using seventhslide::model::DisplayAction;
    using seventhslide::model::MediaWork;
    using Strip = seventhslide::model::MixerAction;
    using seventhslide::model::OutputWork;
    std::string longest;
    for (int i = 0; i < seventhslide::model::k_longest_message; ++i) {
        longest += "\u3042";
    }
    const auto m = sample_manifest();
    ex::Rundown r{
        .name = "Sunday 30 November",
        .tags = {"Communion"},
        .service_at = "2026-11-30T10:00:00",
        .audio_fades = {{"9f3c", {{"fade_in_ms", 500}}}},
        .timers = {{.name = "Sermon", .length_s = 2100},
                   {.name = "Welcome", .kind = seventhslide::model::TimerKind::Elapsed, .limit_s = 180},
                   {.name = "Doors", .kind = seventhslide::model::TimerKind::CountdownTo,
                    .time_of_day_s = 34200}}};
    const auto row = [](ContentKind kind, std::string title) {
        return ex::RundownRow{.kind = kind, .title = std::move(title)};
    };
    auto song = row(ContentKind::Song, "Amazing Grace");
    song.item = "items/0001.json";
    song.stack_id = "lyrics";
    song.stack_name = "Lyrics";
    song.actions = {ex::RowPlay{2}, ex::RowClear{"audio", "Audio"},
                    ex::RowTimer{seventhslide::model::TimerWork::Reset, "Sermon", true},
                    ex::RowTimer{seventhslide::model::TimerWork::Start, "Doors", false},
                    ex::RowDisplay{{.what = Display::Blank, .on = false}, ""},
                    ex::RowDisplay{{.what = Display::Freeze, .of = DisplayAction::Of::Output, .id = "9f3c"}, ""},
                    ex::RowDisplay{{.what = Display::Blank, .of = DisplayAction::Of::Stack, .id = "audio"}, "Audio"},
                    seventhslide::model::MessageAction{longest}, seventhslide::model::MessageAction{},
                    ex::RowMedia{{.work = MediaWork::Pause, .stack_id = "audio"}, "Audio"},
                    ex::RowMedia{{.work = MediaWork::Skip, .stack_id = "audio", .seconds = -10}, "Audio"},
                    ex::RowMixer{{Strip::Work::Level, Strip::Of::Stack, "audio", -12.5}, "Audio"},
                    ex::RowMixer{{Strip::Work::Level, Strip::Of::Output, "9f3c", -96.0}, ""},
                    ex::RowMixer{{Strip::Work::Mute, Strip::Of::Output, "9f3c"}, ""},
                    ex::RowMixer{{Strip::Work::Unmute, Strip::Of::Stack, "audio"}, "Audio"},
                    ex::RowOutput{{OutputWork::HideStack, "audio", "9f3c"}, "Audio"},
                    ex::RowOutput{{OutputWork::ShowContent, "video", "9f3c"}, ""}};
    auto video = row(ContentKind::Video, "Welcome loop");
    video.file = "Media/02 Welcome loop.mp4";
    video.data = {{"autoplay", true}, {"loop", true}};
    auto picture = row(ContentKind::Image, "Bake sale");
    picture.file = "Media/03 Bake sale.jpg";
    auto web = row(ContentKind::Web, "Giving");
    web.data = {{"name", "Giving"}, {"url", "https://example.org/give"}, {"width", 1920}, {"height", 1080}, {"zoom", 1.0}};
    auto live = row(ContentKind::Live, "Stream");
    live.data = {{"kind", "stream"}, {"name", "Stream"}, {"url", "srt://host:9000?passphrase=secret"}};
    auto divider = row(ContentKind::Divider, "Sermon");
    divider.data = {{"advance_ms", 12000}, {"loop", true}, {"play_next", true}};
    divider.actions = song.actions;
    for (auto& action : divider.actions) {
        action.header_only = true;
    }
    r.rows = {song, video, picture, web, live, divider};

    std::string refusal;
    const auto back = ex::read_rundown(nlohmann::json::parse(ex::to_json(r).dump()), m.items, refusal);
    REQUIRE(back);
    CHECK(*back == r);

    const auto good = ex::to_json(r);
    const auto refused = [&](const char* pointer, nlohmann::json value) {
        return !ex::read_rundown(with(good, pointer, std::move(value)), m.items, refusal);
    };
    CHECK(refused("/rows/0/item", "items/0009.json"));
    CHECK(refused("/rows/1/files", {"../escape.mp4"}));
    CHECK(refused("/rows/0/actions", {{{"play", 99}}}));
    CHECK(refused("/rows/0/actions", {7}));
    CHECK(refused("/rows/0/actions", {{{"clear", "main"}}}));
    CHECK(refused("/rows/0/actions", {{{"start_timer", "Sermon"}}}));
    CHECK(refused("/rows/0/actions", {{{"start_timer", {{"service", true}}}}}));
    CHECK(refused("/rows/0/actions", {{{"start_timer", {{"name", "Sermon"}, {"service", 1}}}}}));
    CHECK(refused("/rows/0/actions", {{{"blank", "yes"}}}));
    CHECK(refused("/rows/0/actions", {{{"blank", true}, {"output", 7}}}));
    CHECK(refused("/rows/0/actions", {{{"message", 7}}}));
    CHECK(refused("/rows/0/actions", {{{"pause_media", "audio"}}}));
    CHECK(refused("/rows/0/actions", {{{"seek_media", {{"id", "audio"}}}}}));
    CHECK(refused("/rows/0/actions", {{{"seek_media", {{"id", "audio"}}}, {"seconds", 360000}}}));
    const nlohmann::json audio{{"id", "audio"}};
    CHECK(refused("/rows/0/actions", {{{"level", 0.5}, {"stack", audio}}}));
    CHECK(refused("/rows/0/actions", {{{"level", -96.5}, {"stack", audio}}}));
    CHECK(refused("/rows/0/actions", {{{"level", nullptr}, {"stack", audio}}}));
    CHECK(refused("/rows/0/actions", {{{"level", "-6"}, {"stack", audio}}}));
    CHECK(refused("/rows/0/actions", {{{"level", -6}, {"stack", "audio"}}}));
    CHECK(refused("/rows/0/actions", {{{"mute", 1}, {"output", "9f3c"}}}));
    // On no strip or on two, it is passed over.
    const auto odd = ex::read_rundown(
        with(good, "/rows/0/actions",
             {{{"mute", true}}, {{"level", -6}}, {{"level", -6}, {"stack", audio}, {"output", "9f3c"}},
              {{"level", -6}, {"stack", audio}}}),
        m.items, refusal);
    REQUIRE(odd);
    CHECK(odd->rows[0].actions
          == std::vector<ex::RowAction>{ex::RowMixer{{Strip::Work::Level, Strip::Of::Stack, "audio", -6.0}, ""}});
    CHECK(refused("/rows/0/actions", {{{"show_stack", "audio"}, {"output", "9f3c"}}}));
    CHECK(refused("/rows/0/actions", {{{"show_stack", {{"id", "audio"}}}}}));
    CHECK(refused("/rows/0/actions", {{{"show_content", 7}, {"output", "9f3c"}}}));
    CHECK(refused("/rows/5/actions", {{{"message", "x"}, {"header_only", 1}}}));
    CHECK(refused("/rows/0/kind", "nothing"));
    CHECK(refused("/rows/0/kind", "image_folder"));
    CHECK(refused("/timers/0/length_s", 0));
    // One that names what is not known here is passed over, not read as another's.
    const auto newer = ex::read_rundown(
        with(good, "/rows/0/actions",
             {{{"blank", true}, {"group", "x"}},
              {{"blank", true}, {"output", "9f3c"}, {"group", "x"}},
              {{"blank", true}, {"output", "9f3c"}, {"stack", {{"id", "audio"}}}},
              {{"freeze", true}, {"stack", nullptr}},
              {{"freeze", nullptr}},
              {{"show_content", "smell"}, {"output", "9f3c"}}}),
        m.items, refusal);
    REQUIRE(newer);
    CHECK(newer->rows[0].actions.empty());
    // Only a divider has a header.
    const auto song_header = ex::read_rundown(
        with(good, "/rows/0/actions", {{{"message", "x"}, {"header_only", true}}}), m.items, refusal);
    REQUIRE(song_header);
    REQUIRE(song_header->rows[0].actions.size() == 1);
    CHECK_FALSE(song_header->rows[0].actions[0].header_only);
    // A package made before services had timers has none.
    auto j = good;
    j.erase("timers");
    const auto older = ex::read_rundown(j, m.items, refusal);
    REQUIRE(older);
    CHECK(older->timers.empty());
}

TEST_CASE("A deck goes only to an output of exactly its shape", "[freeform-files]")
{
    const ex::BundleOutput hd{"x", "Main", {1920, 1080}};
    const std::vector<ex::LibraryOutput> outputs = {
        {"a", "4K", {3840, 2160}},
        {"b", "Laptop", {1366, 768}},
        {"c", "Wide", {1920, 1200}},
        {"d", "Small", {1280, 720}},
    };
    CHECK(ex::outputs_that_fit(hd, outputs) == std::vector<std::size_t>{0, 3});
    const ex::BundleOutput laptop{"y", "Laptop", {1366, 768}};
    CHECK(ex::outputs_that_fit(laptop, outputs) == std::vector<std::size_t>{1});
}

TEST_CASE("The first choice of outputs: id, then name, then the first free of its shape", "[freeform-files]")
{
    const std::vector<ex::BundleOutput> file = {
        {"main", "Main", {1920, 1080}},
        {"other", "STAGE", {1920, 1080}},
        {"third", "Lobby", {1920, 1080}},
        {"square", "Square", {1080, 1080}},
    };
    const std::vector<ex::LibraryOutput> library = {
        {"aa", "Lobby TV", {1280, 720}},
        {"main", "Projector", {1920, 1080}},
        {"bb", "Stage", {3840, 2160}},
        {"cc", "Stream", {1920, 1080}},
    };
    const auto mapping = ex::suggest_mapping(file, library);
    CHECK(mapping == ex::OutputMapping{"main", "bb", "aa", ""});
    CHECK(ex::mapping_refusal(file, library, mapping).empty());

    // A name of another shape is not a match.
    const std::vector<ex::BundleOutput> four_three = {{"z", "Stage", {1024, 768}}};
    CHECK(ex::suggest_mapping(four_three, library) == ex::OutputMapping{""});
}

TEST_CASE("A mapping that cannot be used says why", "[freeform-files]")
{
    const std::vector<ex::BundleOutput> file = {{"m", "Main", {1920, 1080}}, {"s", "Stage", {1920, 1080}}};
    const std::vector<ex::LibraryOutput> library = {{"a", "A", {1920, 1080}}, {"b", "B", {1024, 768}}};
    CHECK_FALSE(ex::mapping_refusal(file, library, {"a", "a"}).empty());
    CHECK_FALSE(ex::mapping_refusal(file, library, {"b", ""}).empty());
    CHECK_FALSE(ex::mapping_refusal(file, library, {"zz", ""}).empty());
    CHECK_FALSE(ex::mapping_refusal(file, library, {"", ""}).empty());
    CHECK_FALSE(ex::mapping_refusal(file, library, {"a"}).empty());
    CHECK(ex::mapping_refusal(file, library, {"", "a"}).empty());
}

TEST_CASE("A document lands on its outputs, fitted, with its files repointed", "[freeform-files]")
{
    auto doc = sample_document({"main", "stage", "gone"}, "media/pic.jpg");
    doc.decks[0].hide_verse_refs = true;
    const std::vector<ex::BundleOutput> file = {{"main", "Main", {1920, 1080}}, {"stage", "Stage", {1920, 1080}}};
    const std::vector<ex::LibraryOutput> library = {{"uhd", "UHD", {3840, 2160}}, {"hd", "HD", {1920, 1080}}};

    const auto adapted = ex::adapt_document(doc, file, library, {"uhd", ""}, {{"media/pic.jpg", "1234.jpg"}});
    REQUIRE(adapted.document);
    CHECK(adapted.refusal.empty());
    const auto& out = *adapted.document;
    REQUIRE(out.decks.size() == 1);
    CHECK(out.decks[0].output_id == "uhd");
    CHECK(out.decks[0].canvas == CanvasSize{3840, 2160});
    CHECK(out.decks[0].hide_verse_refs);
    const auto& image = out.decks[0].slides.front().objects.front();
    CHECK(image.filename == "1234.jpg");
    CHECK(image.x == 200);
    CHECK(image.w == 800);
    CHECK(image.h == 400);

    // A file not taken in leaves the reference empty.
    const auto unnamed = ex::adapt_document(doc, file, library, {"", "hd"}, {});
    REQUIRE(unnamed.document);
    CHECK(unnamed.document->decks[0].output_id == "hd");
    CHECK(unnamed.document->decks[0].slides.front().objects.front().filename.empty());

    // Every deck left out.
    const auto none = ex::adapt_document(doc, file, library, {"", ""}, {});
    CHECK_FALSE(none.document);
    CHECK_FALSE(none.refusal.empty());

    // Some 7 MB, but some 14 MB in a record, where its quotes are escaped.
    doc.fields["note"] = std::string(3'500'000, '"');
    const auto large = ex::adapt_document(doc, file, library, {"uhd", ""}, {});
    CHECK_FALSE(large.document);
    CHECK(large.refusal == "It is larger than a library item may be.");
}

TEST_CASE("A line-control document keeps its lines on the decks that land", "[freeform-files]")
{
    auto doc = ff::make_document("Song", {"main", "stage"});
    doc.line_control = true;
    doc.cues = {{"c1", "Line one"}, {"c2", "Line two"}, {"c3", "Line three"}};
    for (auto& deck : doc.decks) {
        deck.slides.resize(2);
        deck.line_to_slide = {0, 0, 1};
    }
    ff::normalize(doc);
    const std::vector<ex::BundleOutput> file = {{"main", "Main", {1920, 1080}}, {"stage", "Stage", {1920, 1080}}};
    const std::vector<ex::LibraryOutput> library = {{"hd", "HD", {1920, 1080}}};
    const auto adapted = ex::adapt_document(doc, file, library, {"", "hd"}, {});
    REQUIRE(adapted.document);
    CHECK(adapted.document->line_control);
    CHECK(adapted.document->cues == doc.cues);
    REQUIRE(adapted.document->decks.size() == 1);
    CHECK(adapted.document->decks[0].line_to_slide == std::vector<int>{0, 0, 1});
}

TEST_CASE("Only the library's outputs' decks leave it", "[freeform-files]")
{
    auto doc = sample_document({"main", "deleted"}, "a.jpg");
    CHECK(ex::keep_decks_of(doc, {{.id = "main"}, {.id = "stage"}}));
    REQUIRE(doc.decks.size() == 1);
    CHECK(doc.decks[0].output_id == "main");
    CHECK_FALSE(ex::keep_decks_of(doc, {{.id = "stage"}}));
    CHECK(ex::entries_named(sample_document({"m"}, "media/x.jpg")) == std::set<std::string>{"media/x.jpg"});
}

TEST_CASE("A Freeform file never says which files of a computer its boxes read", "[freeform-files]")
{
    namespace canvas = seventhslide::canvas;
    seventhslide::test::TempDir tmp;
    auto doc = sample_document({"main"}, "");
    ff::Object box;
    box.id = "o_news";
    box.text_link = {.source = canvas::LinkSource::File, .file = "/home/office/news.txt"};
    doc.decks[0].slides[0].objects = {box};
    ex::BundleSource source;
    source.outputs = {{"main", "Main", {1920, 1080}}};
    source.items.push_back({"News", "", {}, doc, ""});
    const auto file = tmp.path / "News.ssfb";
    REQUIRE(ex::write_bundle(source, file, {}).ok);

    std::string refusal;
    auto opened = ex::open_freeform_file(file, refusal);
    REQUIRE(opened);
    const auto stored = opened->bundle.read(*opened->bundle.find(opened->manifest.items[0].entry), 1 << 20, refusal);
    REQUIRE(stored);
    CHECK(stored->find("office") == std::string::npos);
    REQUIRE(opened->items.at(0).document);
    CHECK(opened->items[0].document->decks[0].slides[0].objects.at(0).text_link
          == canvas::TextLink{.source = canvas::LinkSource::File});
}

TEST_CASE("A Freeform file written opens again with its items, files and fonts", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "one.jpg", "picture bytes");
    write_file(tmp.path / "same.jpg", "picture bytes");  // the same bytes under another name
    write_file(tmp.path / "Lato-Bold.ttf", "font bytes");

    ex::BundleSource source;
    source.made_by = "test";
    source.source_library = "lib-1";
    source.outputs = {{"main", "Main", {1920, 1080}}};
    source.folders = {{"f1", "Easter", ""}};
    source.items.push_back({"Welcome", "f1", {"tag"}, sample_document({"main"}, "one.jpg"), "PNGDATA"});
    source.items.push_back({"Again", "", {}, sample_document({"main"}, "same.jpg"), ""});
    source.items.push_back({"Gone", "", {}, sample_document({"main"}, "missing.jpg"), ""});
    source.media["one.jpg"] = {tmp.path / "one.jpg", "Sunrise", MediaRefKind::Picture};
    source.media["same.jpg"] = {tmp.path / "same.jpg", "Sunrise copy", MediaRefKind::Picture};
    source.media["missing.jpg"] = {{}, "Lost picture", MediaRefKind::Picture};
    seventhslide::db::LibraryFont lato{.filename = "abc.ttf", .display_name = "Lato Bold",
                                       .family = "Lato", .style = "Bold", .bold = true};
    source.fonts.push_back({tmp.path / "Lato-Bold.ttf", lato});
    source.fonts_not_included = {"Gotham"};
    // A picture and a font that are gone by the time they are read.
    source.media["unread.jpg"] = {tmp.path / "unread.jpg", "Unread picture", MediaRefKind::Picture};
    source.fonts.push_back({tmp.path / "unread.ttf",
                            {.filename = "def.ttf", .display_name = "Oswald Regular", .family = "Oswald", .style = "Regular"}});

    const auto file = tmp.path / "Welcome.ssfb";
    const auto written = ex::write_bundle(source, file, {});
    REQUIRE(written.ok);
    CHECK(written.media_not_included == std::vector<std::string>{"Lost picture"});
    CHECK(written.media_unreadable == std::vector<std::string>{"Unread picture"});
    CHECK(written.font_files_unreadable == std::vector<std::string>{"Oswald Regular"});

    std::string refusal;
    const auto opened = ex::open_freeform_file(file, refusal);
    REQUIRE(opened);
    CHECK(refusal.empty());
    CHECK_FALSE(opened->package);
    const auto& m = opened->manifest;
    REQUIRE(m.items.size() == 3);
    CHECK(m.items[0].name == "Welcome");
    CHECK(m.items[0].folder == "f1");
    REQUIRE(m.media.size() == 1);
    CHECK(m.media[0].title == "Sunrise");
    CHECK(m.media[0].size == 13);
    REQUIRE(m.fonts.size() == 1);
    CHECK(m.fonts[0].family == "Lato");
    CHECK(m.media_not_included == std::vector<std::string>{"Lost picture", "Unread picture"});
    CHECK(m.fonts_not_included == std::vector<std::string>{"Gotham", "Oswald"});
    CHECK(ex::read_preview(*opened, 0) == "PNGDATA");
    CHECK(ex::read_preview(*opened, 1).empty());

    REQUIRE(opened->items.size() == 3);
    for (const auto& item : opened->items) {
        REQUIRE(item.document);
    }
    // Both pictures name one entry; the missing one names none.
    const auto& first = opened->items[0].document->decks[0].slides[0].objects[0].filename;
    CHECK(first == m.media[0].entry);
    CHECK(opened->items[1].document->decks[0].slides[0].objects[0].filename == first);
    CHECK(opened->items[2].document->decks[0].slides[0].objects[0].filename.empty());

    std::string error;
    const auto* entry = opened->bundle.find(first);
    REQUIRE(entry != nullptr);
    CHECK(opened->bundle.read(*entry, 100, error) == std::optional<std::string>("picture bytes"));
}

TEST_CASE("A package opens to its bundle, its rundown and its loose files", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "loop.mp4", "video bytes");
    ex::BundleSource source;
    source.outputs = {{"main", "Main", {1920, 1080}}};
    source.items.push_back({"Amazing Grace", "", {}, sample_document({"main"}, ""), ""});
    source.rundown = ex::Rundown{
        .name = "Sunday",
        .rows = {{.kind = ContentKind::Song, .title = "Amazing Grace", .item = ex::item_entry(1)},
                 {.kind = ContentKind::Video, .title = "Loop", .file = "Media/02 Loop.mp4"}}};
    REQUIRE(ex::write_bundle(source, tmp.path / "Sunday.ssfb", {}).ok);

    const auto package = tmp.path / "Sunday.zip";
    const auto written = ex::write_package(package, "Sunday.ssfb", tmp.path / "Sunday.ssfb",
                                           {{"Media/02 Loop.mp4", tmp.path / "loop.mp4"}}, {});
    REQUIRE(written.ok);

    std::string refusal;
    const auto opened = ex::open_freeform_file(package, refusal);
    INFO(refusal);
    REQUIRE(opened);
    REQUIRE(opened->package);
    REQUIRE(opened->rundown);
    CHECK(opened->rundown->name == "Sunday");
    CHECK(opened->rundown->rows.size() == 2);
    const auto* loose = opened->package->find("Media/02 Loop.mp4");
    REQUIRE(loose != nullptr);
    std::string error;
    CHECK(opened->package->read(*loose, 100, error) == std::optional<std::string>("video bytes"));

    // An archive that is neither.
    write_zip(tmp.path / "other.zip", {{"readme.txt", "hello"}});
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "other.zip", refusal));
    CHECK(refusal.find("not a Freeform file") != std::string::npos);
}

TEST_CASE("A file whose documents are at another Freeform schema is refused", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    auto m = plain_manifest();
    m.freeform_schema_version = ff::k_schema_version + 1;
    write_zip(tmp.path / "newer.ssff",
              {{ex::k_manifest_entry, ex::to_json(m).dump()},
               {"items/0001.json", ff::make_document("x", {"main"}).to_json().dump()}});
    std::string refusal;
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "newer.ssff", refusal));
    CHECK(refusal.find("newer SeventhSlide") != std::string::npos);
}

namespace {

/// A Freeform file at ``path`` holding ``documents``, one item each.
void write_items(const fs::path& path, const std::vector<nlohmann::json>& documents)
{
    ex::Manifest m{.freeform_schema_version = ff::k_schema_version};
    for (std::size_t i = 0; i < documents.size(); ++i) {
        m.items.push_back({"items/" + std::to_string(i) + ".json", "", "Item " + std::to_string(i), "", {}});
    }
    std::vector<std::pair<std::string_view, std::string>> entries{{ex::k_manifest_entry, ex::to_json(m).dump()}};
    for (std::size_t i = 0; i < documents.size(); ++i) {
        entries.emplace_back(m.items[i].entry, documents[i].dump());
    }
    write_zip(path, entries);
}

}  // namespace

TEST_CASE("A file whose item is past a document limit refuses only that item", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    auto past = ff::make_document("Past", {"main"}).to_json();
    past["decks"] = nlohmann::json(ff::k_max_decks + 1, past["decks"][0]);
    write_items(tmp.path / "two.ssff", {ff::make_document("Fine", {"main"}).to_json(), past});
    std::string refusal;
    const auto opened = ex::open_freeform_file(tmp.path / "two.ssff", refusal);
    REQUIRE(opened);
    REQUIRE(opened->items.size() == 2);
    CHECK(opened->items[0].document);
    CHECK_FALSE(opened->items[1].document);
    CHECK(opened->items[1].refusal.find("at most 64 outputs") != std::string::npos);
}

TEST_CASE("A file whose documents together come to too many slides is refused", "[freeform-files]")
{
    // Each a few kilobytes: 64 decks, one of the most slides a deck may
    // hold, the rest evened to it once loaded.
    auto doc = ff::make_document("Long", {"main"}).to_json();
    doc["decks"] = nlohmann::json(ff::k_max_decks, nlohmann::json::object());
    doc["decks"][0]["slides"] = nlohmann::json(ff::k_max_slides_per_deck, nlohmann::json::object());
    REQUIRE(ff::document_refusal(doc).empty());
    const auto per_item = ff::loaded_size(doc).slides;
    REQUIRE(per_item == ff::k_max_decks * ff::k_max_slides_per_deck);

    seventhslide::test::TempDir tmp;
    write_items(tmp.path / "long.ssff",
                std::vector<nlohmann::json>(ex::k_max_opened_slides / per_item + 1, doc));
    std::string refusal;
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "long.ssff", refusal));
    CHECK(refusal.find("more Freeform slides and objects than can be imported at once") != std::string::npos);
}

TEST_CASE("A document's loaded size counts its decks as they will be evened", "[freeform-files]")
{
    auto doc = ff::make_document("Size", {"a", "b", "c"}).to_json();
    doc["decks"][0]["slides"] = nlohmann::json(
        5, nlohmann::json{{"objects", nlohmann::json::array({nlohmann::json::object()})}});
    doc["decks"][1]["slides"] = nlohmann::json::array();
    auto size = ff::loaded_size(doc);
    CHECK(size.slides == 15);
    CHECK(size.objects == 5);
    doc["line_control"] = true;
    size = ff::loaded_size(doc);
    CHECK(size.slides == 5 + 1 + 1);
}

TEST_CASE("Fonts come in only where the library has no face in the slot", "[freeform-files]")
{
    auto m = sample_manifest();
    const std::string sha_b(64, 'b');
    const std::string sha_c(64, 'c');
    m.fonts = {
        {"fonts/" + k_sha_a + ".ttf", "Lato", "Bold", true, false, 1, k_sha_a},
        {"fonts/" + sha_b + ".ttf", "Lato", "Regular", false, false, 1, sha_b},
        {"fonts/" + sha_c + ".ttf", "Unused", "Regular", false, false, 1, sha_c},
    };
    seventhslide::db::LibraryFont own{.filename = "other.ttf", .family = "lato", .bold = true};
    std::vector<std::string> kept;
    const auto take = ex::fonts_to_take(m, {"Lato"}, {own}, kept);
    CHECK(take == std::vector<std::size_t>{1});
    CHECK(kept == std::vector<std::string>{"Lato Bold"});

    // The same file already here is said nothing of.
    seventhslide::db::LibraryFont same = own;
    same.filename = k_sha_a + ".ttf";
    kept.clear();
    CHECK(ex::fonts_to_take(m, {"LATO"}, {same}, kept) == std::vector<std::size_t>{1});
    CHECK(kept.empty());
}

TEST_CASE("Folders that loop or nest too deep are refused", "[freeform-files]")
{
    auto m = sample_manifest();
    const auto refused = [&](std::vector<ex::BundleFolder> folders) {
        auto copy = m;
        copy.folders = std::move(folders);
        for (auto& item : copy.items) {
            item.folder.clear();
        }
        std::string refusal;
        return !ex::read_manifest(ex::to_json(copy), refusal).has_value();
    };
    CHECK(refused({{"a", "A", "a"}}));                                  // its own parent
    CHECK(refused({{"a", "A", "b"}, {"b", "B", "c"}, {"c", "C", "b"}}));  // a loop that a hangs off
    CHECK(refused({{"a", "A", "missing"}}));
    CHECK_FALSE(refused({{"a", "A", ""}, {"b", "B", "a"}, {"c", "C", "b"}}));

    // One inside another as deep as a file may have them, and one deeper.
    const auto chain = [](int depth) {
        std::vector<ex::BundleFolder> folders;
        for (int i = 0; i < depth; ++i) {
            folders.push_back({"k" + std::to_string(i), "F", i == 0 ? std::string() : "k" + std::to_string(i - 1)});
        }
        return folders;
    };
    CHECK_FALSE(refused(chain(ex::k_max_folder_depth)));
    CHECK(refused(chain(ex::k_max_folder_depth + 1)));
    CHECK(refused(chain(5000)));
}

TEST_CASE("A file that holds nothing is refused", "[freeform-files]")
{
    auto m = sample_manifest();
    m.items.clear();
    m.has_rundown = false;
    std::string refusal;
    CHECK_FALSE(ex::read_manifest(ex::to_json(m), refusal));
    CHECK(refusal.find("nothing") != std::string::npos);
}

TEST_CASE("A rundown row keeps only what its kind holds, of the types it holds", "[freeform-files]")
{
    const auto m = sample_manifest();
    const ex::Rundown r{
        .name = "S",
        .rows = {{.kind = ContentKind::Video, .title = "Loop", .file = "Media/01 Loop.mp4"},
                 {.kind = ContentKind::Image, .title = "Notices"}}};
    auto j = ex::to_json(r);
    j["rows"][0]["data"] = {{"loop", "yes"}, {"autoplay", false}, {"filename", "../../x"}};
    j["rows"][0]["actions"] = {{{"play", 0}}, {{"something_later", 5}}, {{"play", 1}}};
    j["rows"][1]["data"] = {{"filename", "../../x"}};
    std::string refusal;
    const auto back = ex::read_rundown(j, m.items, refusal);
    REQUIRE(back);
    CHECK(back->rows[0].data == nlohmann::json{{"autoplay", false}});
    // Neither itself nor what is not known here.
    CHECK(back->rows[0].actions == std::vector<ex::RowAction>{ex::RowPlay{1}});
    CHECK(back->rows[1].data == nlohmann::json::object());

    // A media row may come without its file, never with two.
    j = ex::to_json(r);
    j["rows"][0]["files"] = nlohmann::json::array();
    CHECK(ex::read_rundown(j, m.items, refusal));
    j["rows"][0]["files"] = {"Media/a.mp4", "Media/b.mp4"};
    CHECK_FALSE(ex::read_rundown(j, m.items, refusal));
}

TEST_CASE("An entry's name keeps only an extension a reader takes", "[freeform-files]")
{
    CHECK(ex::media_entry(k_sha_a, ".Jpeg") == "media/" + k_sha_a + ".jpeg");
    CHECK(ex::media_entry(k_sha_a, ".my picture") == "media/" + k_sha_a);
    CHECK(ex::media_entry(k_sha_a, ".ünï") == "media/" + k_sha_a);
    CHECK(ex::media_entry(k_sha_a, ".abcdefghijk") == "media/" + k_sha_a);
    CHECK(ex::is_entry_in(ex::media_entry(k_sha_a, ".my picture"), ex::k_media_dir));
}

TEST_CASE("File outputs of one shape each get an output of it while there are any", "[freeform-files]")
{
    // Shapes match exactly, so outputs of one shape fit the same outputs here
    // and those of different shapes fit none in common.
    const std::vector<ex::BundleOutput> file = {
        {"a", "A", {1920, 1080}}, {"b", "B", {1920, 1080}}, {"c", "C", {1920, 1080}}, {"w", "W", {1920, 1200}}};
    const std::vector<ex::LibraryOutput> library = {
        {"x", "X", {1920, 1080}}, {"y", "Y", {1280, 720}}, {"z", "Z", {2560, 1600}}};
    CHECK(ex::suggest_mapping(file, library) == ex::OutputMapping{"x", "y", "", "z"});
}

TEST_CASE("An output here takes one deck, whatever the file says", "[freeform-files]")
{
    auto doc = sample_document({"main", "main"}, "");  // two decks for one output
    const std::vector<ex::BundleOutput> file = {{"main", "Main", {1920, 1080}}};
    const std::vector<ex::LibraryOutput> library = {{"hd", "HD", {1920, 1080}}};
    const auto adapted = ex::adapt_document(doc, file, library, {"hd"}, {});
    REQUIRE(adapted.document);
    CHECK(adapted.document->decks.size() == 1);
}

TEST_CASE("A Freeform file stopped while its files are named or packed leaves nothing", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "big.bin", std::string(3 << 20, 'z'));
    ex::BundleSource source;
    source.outputs = {{"main", "Main", {1920, 1080}}};
    source.items.push_back({"Big", "", {}, sample_document({"main"}, "big.png"), ""});
    source.media["big.png"] = {tmp.path / "big.bin", "Big", MediaRefKind::Picture};
    // Stopped as it is named, before any of it is packed.
    const auto at_once = ex::write_bundle(source, tmp.path / "out.ssfb",
                                          [](std::uint64_t, std::uint64_t) { return false; });
    CHECK_FALSE(at_once.ok);
    CHECK(at_once.stopped);
    CHECK_FALSE(fs::exists(tmp.path / "out.ssfb"));

    int calls = 0;
    // Past the first read (naming the file), into the second (packing it).
    const auto written = ex::write_bundle(source, tmp.path / "out.ssfb", [&calls](std::uint64_t done, std::uint64_t total) {
        ++calls;
        return done < total * 3 / 4;
    });
    CHECK_FALSE(written.ok);
    CHECK(written.stopped);
    CHECK(calls > 3);
    CHECK_FALSE(fs::exists(tmp.path / "out.ssfb"));
}

TEST_CASE("A file whose entries are not as its manifest says is refused", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    auto m = plain_manifest();
    m.media = sample_manifest().media;
    const auto write = [&](const fs::path& path, std::uint64_t media_size, bool with_media) {
        auto copy = m;
        copy.media[0].size = media_size;
        std::vector<std::pair<std::string_view, std::string>> entries{
            {ex::k_manifest_entry, ex::to_json(copy).dump()},
            {"items/0001.json", ff::make_document("x", {"main"}).to_json().dump()}};
        if (with_media) {
            entries.emplace_back(copy.media[0].entry, "0123456789");
        }
        write_zip(path, entries);
    };
    std::string refusal;
    write(tmp.path / "good.ssfb", 10, true);
    CHECK(ex::open_freeform_file(tmp.path / "good.ssfb", refusal));
    write(tmp.path / "size.ssfb", 11, true);
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "size.ssfb", refusal));
    write(tmp.path / "gone.ssfb", 10, false);
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "gone.ssfb", refusal));

    // A package holding two Freeform files, each sound, is not one.
    const auto bundle = read_file(tmp.path / "good.ssfb");
    write_zip(tmp.path / "one.zip", {{"One.ssfb", bundle}});
    REQUIRE(ex::open_freeform_file(tmp.path / "one.zip", refusal));  // one is a package
    write_zip(tmp.path / "two.zip", {{"One.ssfb", bundle}, {"Two.ssfb", bundle}});
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "two.zip", refusal));
    CHECK(refusal.find("not a Freeform file") != std::string::npos);
}

TEST_CASE("A file without a font its manifest names, or named only .ssfb in an archive, is refused",
          "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    auto m = plain_manifest();
    m.fonts = sample_manifest().fonts;
    const auto manifest = ex::to_json(m).dump();
    const auto item = ff::make_document("x", {"main"}).to_json().dump();
    write_zip(tmp.path / "good.ssfb", {{ex::k_manifest_entry, manifest},
                                       {"items/0001.json", item},
                                       {m.fonts[0].entry, "01234567890123456789"}});
    std::string refusal;
    REQUIRE(ex::open_freeform_file(tmp.path / "good.ssfb", refusal));
    write_zip(tmp.path / "gone.ssfb", {{ex::k_manifest_entry, manifest}, {"items/0001.json", item}});
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "gone.ssfb", refusal));
    CHECK(refusal.find("fonts are missing") != std::string::npos);

    const auto bundle = read_file(tmp.path / "good.ssfb");
    write_zip(tmp.path / "upper.zip", {{"SUNDAY.SSFB", bundle}});
    CHECK(ex::open_freeform_file(tmp.path / "upper.zip", refusal));
    write_zip(tmp.path / "nameless.zip", {{".ssfb", bundle}});
    CHECK_FALSE(ex::open_freeform_file(tmp.path / "nameless.zip", refusal));
}

TEST_CASE("A package stopped while it is packed leaves nothing", "[freeform-files]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "Sunday.ssfb", "bundle");
    write_file(tmp.path / "loop.mp4", std::string(3 << 20, 'z'));
    // Past the first read of the files, into the second.
    const auto written = ex::write_package(tmp.path / "Sunday.zip", "Sunday.ssfb", tmp.path / "Sunday.ssfb",
                                           {{"Media/01 Loop.mp4", tmp.path / "loop.mp4"}},
                                           [](std::uint64_t done, std::uint64_t total) { return done < total * 3 / 4; });
    CHECK_FALSE(written.ok);
    CHECK(written.stopped);
    CHECK(written.error.empty());
    CHECK_FALSE(fs::exists(tmp.path / "Sunday.zip"));
}

TEST_CASE("A name longer than a file keeps is cut, not refused", "[freeform-files]")
{
    auto m = sample_manifest();
    std::string name;
    for (int i = 0; i < 300; ++i) {
        name += "é";  // two bytes each: 600 in all
    }
    m.items[0].name = name;
    std::string refusal;
    const auto back = ex::read_manifest(ex::to_json(m), refusal);
    REQUIRE(back);
    CHECK(back->items[0].name.size() == 400);
    CHECK(back->items[0].name.substr(0, 2) == "é");
}
