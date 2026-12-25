// Freeform files and service packages end to end: exported from one library
// by session.exporter and imported into another by session.freeformImport,
// whose outputs have other ids and sizes.

#include <catch2/generators/catch_generators.hpp>

#include "file_test_helpers.hpp"
#include "font_fixtures.hpp"
#include "pixel_compare.hpp"
#include "session_facade_fixture.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "theme_test_helpers.hpp"

#include "export_controller.hpp"
#include "font_controller.hpp"
#include "font_store.hpp"
#include "freeform_import_controller.hpp"
#include "freeform_library_controller.hpp"
#include "media_controller.hpp"
#include "preview_resources.hpp"
#include "timers_controller.hpp"

#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/media/convert.hpp>
#include <seventhslide/session/still_frames.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/render/scene_compositor.hpp>

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <array>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

using seventhslide::app::FreeformImportController;
using seventhslide::app::SessionFacade;
using seventhslide::db::MediaKind;
using seventhslide::test::facade::build_context;
using seventhslide::test::facade::main_and_hall;
using seventhslide::test::read_file;
using seventhslide::test::wait_for_export;
using seventhslide::test::wait_for_reply;
using seventhslide::test::wait_until;
using seventhslide::test::write_file;
namespace ff = seventhslide::freeform;
namespace model = seventhslide::model;

namespace {

[[nodiscard]] QString url_of(const fs::path& path)
{
    return QUrl::fromLocalFile(QString::fromStdString(path.string())).toString();
}

[[nodiscard]] QVariantMap wait_for_read(FreeformImportController& import, qint64 id)
{
    return wait_for_reply<QVariantMap>(import, &FreeformImportController::fileRead, id, 60000);
}

[[nodiscard]] QVariantMap wait_for_import(FreeformImportController& import, qint64 id)
{
    return wait_for_reply<QVariantMap>(import, &FreeformImportController::importFinished, id, 60000);
}

/// ``file`` as ``import`` reads it, which must go well.
QVariantMap read_ok(FreeformImportController& import, const fs::path& file)
{
    auto summary = wait_for_read(import, import.readFile(url_of(file)));
    INFO(summary.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE_FALSE(summary.contains(QStringLiteral("error")));
    return summary;
}

/// What import ``id`` came to, which must go well.
QVariantMap import_ok(FreeformImportController& import, qint64 id)
{
    auto result = wait_for_import(import, id);
    INFO(result.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    return result;
}

[[nodiscard]] std::string png_of(const QImage& image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    REQUIRE(image.save(&buffer, "PNG"));
    return bytes.toStdString();
}

[[nodiscard]] std::string png_bytes(QColor color)
{
    QImage image(16, 9, QImage::Format_RGB32);
    image.fill(color);
    return png_of(image);
}

[[nodiscard]] model::OutputConfig output(SessionFacade& facade, std::string id, std::string name, int w, int h)
{
    auto oc = facade.library_show().session().outputs().front();
    oc.id = std::move(id);
    oc.name = std::move(name);
    oc.canvas_width = w;
    oc.canvas_height = h;
    return oc;
}

/// Put ``bytes`` in the open library as the file ``name``, called ``title``.
void add_file(SessionFacade& facade, MediaKind kind, std::string_view name, std::string_view title,
              const std::string& bytes)
{
    write_file(facade.media_root() / seventhslide::db::media_subdir(kind) / name, bytes);
    facade.media_repo()->upsert_file(kind, name, title);
}

/// Add these fixture fonts to the open library.
void add_fonts(SessionFacade& facade, std::initializer_list<std::string_view> files)
{
    seventhslide::app::FontStore fonts(*facade.open_library().database(), facade.media_root());
    for (const auto file : files) {
        CAPTURE(file);
        REQUIRE(fonts.import_file(seventhslide::test::fixture_font(file)).error.empty());
    }
}

/// Give the open library an SSFixture Sans Regular of its own, made in ``folder``:
/// other bytes than the fixture's, in the same slot. The name of its file.
[[nodiscard]] std::string add_own_face(SessionFacade& facade, const fs::path& folder)
{
    const auto file = folder / "own-regular.ttf";
    write_file(file, read_file(seventhslide::test::fixture_font("SSFixtureSans-Regular.ttf"))
                         + std::string(4, '\0'));
    seventhslide::app::FontStore fonts(*facade.open_library().database(), facade.media_root());
    const auto added = fonts.import_file(file);
    REQUIRE(added.error.empty());
    REQUIRE(added.faces.size() == 1);
    return added.faces.front().filename;
}

/// A document with a picture and a line of text in ``family`` on each output.
[[nodiscard]] ff::Document sample_document(std::string name, const std::vector<std::string>& outputs,
                                           const std::string& picture, std::string_view family)
{
    auto doc = ff::make_document(std::move(name), outputs);
    for (auto& deck : doc.decks) {
        ff::Object image;
        image.type = ff::ObjectType::Image;
        image.filename = picture;
        image.x = 100;
        image.y = 50;
        image.w = 400;
        image.h = 225;
        ff::Object text;
        text.type = ff::ObjectType::Text;
        text.text = "Welcome";
        text.font_family = std::string(family);
        deck.slides.front().objects = {image, text};
    }
    return doc;
}

}  // namespace

TEST_CASE("A Freeform file goes from one library to another with its folders, files and fonts",
          "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    const auto picture = png_bytes(Qt::red);

    // The library it leaves: a 16:9 output and a 4:3 one.
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080), output(from, "src-stage", "Stage", 1024, 768)});
    add_file(from, MediaKind::Image, "aaa.png", "Sunrise", picture);
    add_fonts(from, {"SSFixtureSans-Regular.ttf", "SSFixtureSans-Bold.ttf"});
    auto* repo = from.freeformLibrary()->repo();
    const auto easter = repo->folders().create("Easter");
    model::FreeformItem welcome{
        .name = "Welcome", .folder_id = easter,
        .document = sample_document("Welcome", {"src-main", "src-stage"}, "aaa.png",
                                    seventhslide::test::k_fixture_sans)
                        .to_json(),
        .tags = {"easter"}};
    (void)repo->create_item(welcome);
    model::FreeformItem notices{
        .name = "Notices",
        .document = sample_document("Notices", {"src-main", "src-stage"}, "aaa.png",
                                    seventhslide::test::k_fixture_sans)
                        .to_json()};
    const auto notices_id = repo->create_item(notices);

    auto& exporter = *from.exporter();
    const auto exported = wait_for_export(
        exporter, exporter.exportFreeformFile(QVariantList{QVariant::fromValue<qint64>(notices_id)},
                                              QVariantList{QVariant::fromValue<qint64>(easter)},
                                              url_of(out.path / "Sunday things")));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    CHECK(exported.value(QStringLiteral("count")).toInt() == 2);
    const auto file = out.path / "Sunday things.ssfb";
    REQUIRE(fs::exists(file));
    for (const auto& entry : fs::directory_iterator(out.path)) {
        CHECK(entry.path().filename().string().front() != '.');  // no staging left
    }
    {
        std::string refusal;
        const auto opened = seventhslide::exchange::open_freeform_file(file, refusal);
        REQUIRE(opened);
        CHECK(opened->manifest.media.size() == 1);  // one picture, named by both
        CHECK(opened->manifest.fonts.size() == 2);
        CHECK(opened->manifest.folders.size() == 1);
        CHECK_FALSE(seventhslide::exchange::read_preview(*opened, 0).empty());
    }

    // The library it comes into: other ids, a 4K output and a laptop's, and
    // the picture already, under a name of its own.
    MediaFacade to;
    to.set_outputs({output(to, "dst-uhd", "Projector", 3840, 2160), output(to, "dst-laptop", "Laptop", 1366, 768)});
    add_file(to, MediaKind::Image, "zzz.png", "Old sunrise", picture);

    auto& import = *to.freeformImport();
    const auto summary = read_ok(import, file);
    // Its size as Convert says one, from the same bytes.
    CHECK(summary.value(QStringLiteral("bytesText")).toString()
          == QString::fromStdString(
              seventhslide::media::format_file_size(static_cast<std::int64_t>(picture.size()))));
    const auto items = summary.value(QStringLiteral("items")).toList();
    REQUIRE(items.size() == 2);
    const auto outputs = summary.value(QStringLiteral("outputs")).toList();
    REQUIRE(outputs.size() == 2);
    const auto main = outputs[0].toMap();
    CHECK(main.value(QStringLiteral("shape")).toString() == QStringLiteral("16:9"));
    REQUIRE(main.value(QStringLiteral("choices")).toList().size() == 1);  // not the laptop's 683:384
    CHECK(main.value(QStringLiteral("suggested")).toString() == QStringLiteral("dst-uhd"));
    CHECK(outputs[1].toMap().value(QStringLiteral("choices")).toList().isEmpty());
    CHECK(outputs[1].toMap().value(QStringLiteral("suggested")).toString().isEmpty());

    // Two outputs of the file cannot share one here.
    const auto twice = wait_for_import(
        import, import.importRead({{QStringLiteral("items"), QVariantList{0, 1}},
                                   {QStringLiteral("mapping"), QStringList{"dst-uhd", "dst-uhd"}}}));
    CHECK_FALSE(twice.value(QStringLiteral("ok")).toBool());

    const auto result = import_ok(
        import, import.importRead({{QStringLiteral("items"), QVariantList{0, 1}},
                                   {QStringLiteral("mapping"), QStringList{"dst-uhd", ""}},
                                   {QStringLiteral("folderName"), QStringLiteral("Sunday things")}}));
    CHECK(result.value(QStringLiteral("items")).toInt() == 2);

    // The folders: the one named, with the file's beneath it.
    auto* to_repo = to.freeformLibrary()->repo();
    const auto tree = to_repo->folders();
    const auto top = tree.children(std::nullopt);
    REQUIRE(top.size() == 1);
    CHECK(top[0].name == "Sunday things");
    const auto inner = tree.children(top[0].id);
    REQUIRE(inner.size() == 1);
    CHECK(inner[0].name == "Easter");
    const auto in_easter = to_repo->list_items_in_folder(inner[0].id);
    REQUIRE(in_easter.size() == 1);
    CHECK(in_easter[0].name == "Welcome");
    CHECK(in_easter[0].tags == std::vector<std::string>{"easter"});

    // The document: on the 4K output alone, scaled, naming a picture of its
    // own, not the library's, though the library has the same bytes.
    const auto doc = ff::load_document(in_easter[0].document, "Welcome");
    REQUIRE(doc);
    REQUIRE(doc->decks.size() == 1);
    CHECK(doc->decks[0].output_id == "dst-uhd");
    CHECK(doc->decks[0].canvas == seventhslide::geom::CanvasSize{3840, 2160});
    const auto& image = doc->decks[0].slides[0].objects[0];
    const auto own = ff::own_media_of(image.filename);
    REQUIRE(own);
    CHECK(own->owner == in_easter[0].uid);
    CHECK(ff::own_media_title(own->name) == "Sunrise.png");
    CHECK(read_file(ff::own_media_path(to.media_root(), *own)) == picture);
    CHECK(image.x == 200);
    CHECK(image.w == 800);
    // The library lists what it had, and nothing more.
    CHECK(to.media_repo()->list_files(MediaKind::Image, false).size() == 1);
    // The other item has the picture too, in a folder of its own.
    const auto at_top = to_repo->list_items_in_folder(top[0].id);
    REQUIRE(at_top.size() == 1);
    const auto other = ff::load_document(at_top[0].document, "Notices");
    REQUIRE(other);
    const auto other_own = ff::own_media_of(other->decks[0].slides[0].objects[0].filename);
    REQUIRE(other_own);
    CHECK(other_own->owner == at_top[0].uid);
    CHECK(other_own->owner != own->owner);
    CHECK(read_file(ff::own_media_path(to.media_root(), *other_own)) == picture);

    // The fonts come once the font controller has taken them.
    seventhslide::db::FontRepository to_fonts(*to.open_library().database());
    CHECK(wait_until([&] { return to_fonts.list_family(seventhslide::test::k_fixture_sans).size() == 2; }));

    // What was read is gone with the import.
    const auto again = wait_for_import(import, import.importRead({{QStringLiteral("items"), QVariantList{0}},
                                                                  {QStringLiteral("mapping"), QStringList{"dst-uhd", ""}}}));
    CHECK_FALSE(again.value(QStringLiteral("ok")).toBool());
}

TEST_CASE("A Freeform file carries no picture a fill let go", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    for (const char* fn : {"shown.png", "left.png"}) {
        add_file(from, MediaKind::Image, fn, fn, png_bytes(Qt::red));
    }
    // Its text box's fill was a picture before it was a colour.
    model::FreeformItem card{
        .name = "Card",
        .document = sample_document("Card", {"src-main"}, "shown.png",
                                    seventhslide::test::k_fixture_sans)
                        .to_json()};
    auto& box = card.document["decks"][0]["slides"][0]["objects"][1];
    box["fill"] = "#123456";
    box["fill_picture"] = {{"file", "left.png"}, {"fit", "cover"}};
    const auto id = from.freeformLibrary()->repo()->create_item(card);

    auto& exporter = *from.exporter();
    const auto exported = wait_for_export(
        exporter, exporter.exportFreeformFile(QVariantList{QVariant::fromValue<qint64>(id)}, QVariantList{},
                                              url_of(out.path / "Card")));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    const auto file = out.path / "Card.ssff";
    REQUIRE(fs::exists(file));
    std::string refusal;
    const auto opened = seventhslide::exchange::open_freeform_file(file, refusal);
    INFO(refusal);
    REQUIRE(opened);
    CHECK(opened->manifest.media.size() == 1);
}

TEST_CASE("An item whose picture is still on its way is not exported yet", "[freeform-files][app]")
{
    using seventhslide::app::FileArrival;
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    const ff::OwnMedia own{.owner = std::string(32, 'a'), .name = "1234abcd-Sunrise.jpg"};
    for (const auto& [picture, sync_path] :
         std::map<std::string, std::string>{{"coming.png", "images/coming.png"},
                                            {"/static/videos/coming.mp4", "videos/coming.mp4"},
                                            {ff::own_media_url(own), own.sync_path()}}) {
        CAPTURE(picture);
        model::FreeformItem card{
            .name = "Card",
            .document = sample_document("Card", {"src-main"}, picture,
                                        seventhslide::test::k_fixture_sans)
                            .to_json()};
        const auto id = from.freeformLibrary()->repo()->create_item(card);
        const auto ok = [&] {
            auto& exporter = *from.exporter();
            const auto file = url_of(out.path / ("Card " + std::to_string(id)));
            return wait_for_export(
                       exporter, exporter.exportFreeformFile(QVariantList{QVariant::fromValue<qint64>(id)},
                                                             QVariantList{}, file))
                .value(QStringLiteral("ok"))
                .toBool();
        };
        from.media()->set_arrivals({{sync_path, {FileArrival::State::Queued, 0, 0}}});
        CHECK_FALSE(ok());
        // No computer has it: the item goes without it.
        from.media()->set_arrivals({{sync_path, {FileArrival::State::Nowhere, 0, 0}}});
        CHECK(ok());
    }
}

TEST_CASE("Items that share a picture each have it before the import commits", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    const auto picture = png_bytes(Qt::red);

    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    add_file(from, MediaKind::Image, "aaa.png", "Sunrise", picture);
    auto* repo = from.freeformLibrary()->repo();
    QVariantList ids;
    for (const char* name : {"Welcome", "Notices", "Offering"}) {
        model::FreeformItem item{
            .name = name,
            .document = sample_document(name, {"src-main"}, "aaa.png", "Sans").to_json()};
        ids.push_back(QVariant::fromValue<qint64>(repo->create_item(item)));
    }
    auto& exporter = *from.exporter();
    const auto exported = wait_for_export(
        exporter, exporter.exportFreeformFile(ids, {}, url_of(out.path / "Shared")));
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());

    MediaFacade to;
    to.set_outputs({output(to, "dst-main", "Main", 1920, 1080)});
    auto& import = *to.freeformImport();
    const bool linked = GENERATE(true, false);
    INFO((linked ? "linked" : "copied, as where there are no links"));
    if (!linked) {
        import.copy_instead_of_linking_for_test();
    }
    read_ok(import, out.path / "Shared.ssfb");

    const auto staging = to.media_root() / std::string(model::k_freeform_media_subdir);
    const auto staged = [&] {
        int count = 0;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(staging, ec)) {
            count += seventhslide::library::is_staging_name(entry.path().filename().string()) ? 1 : 0;
        }
        return count;
    };
    const auto id = import.importRead({{QStringLiteral("items"), QVariantList{0, 1, 2}},
                                       {QStringLiteral("mapping"), QStringList{"dst-main"}}});
    // The commit runs on this thread, which waits here without running it:
    // what each item is given, the worker has made.
    QElapsedTimer waited;
    waited.start();
    while (staged() < 3 && waited.elapsed() < 30000) {
        QThread::msleep(10);
    }
    CHECK(staged() == 3);

    const auto result = import_ok(import, id);
    CHECK(staged() == 0);
    std::vector<fs::path> files;
    for (const auto& item : to.freeformLibrary()->repo()->list_items()) {
        const auto doc = ff::load_document(item.document, item.name);
        REQUIRE(doc);
        const auto own = ff::own_media_of(doc->decks[0].slides[0].objects[0].filename);
        REQUIRE(own);
        CHECK(own->owner == item.uid);
        files.push_back(ff::own_media_path(to.media_root(), *own));
        CHECK(read_file(files.back()) == picture);
    }
    REQUIRE(files.size() == 3);
    if (!linked) {
        CHECK_FALSE(fs::equivalent(files[0], files[1]));
        CHECK_FALSE(fs::equivalent(files[1], files[2]));
    }
}

TEST_CASE("A viewer's library takes no import, and a file that is not one is refused", "[freeform-files][app]")
{
    MediaFacade facade;
    const auto file = facade.media_root() / "not-a-bundle.ssfb";
    write_file(file, "these are not the bytes of a ZIP archive at all, no");

    auto& import = *facade.freeformImport();
    const auto damaged = wait_for_read(import, import.readFile(url_of(file)));
    CHECK_FALSE(damaged.value(QStringLiteral("error")).toString().isEmpty());

    facade.set_read_only(true);
    const auto viewer = wait_for_read(import, import.readFile(url_of(file)));
    CHECK(viewer.value(QStringLiteral("error")).toString().contains(QStringLiteral("viewer")));
}

TEST_CASE("A service's package carries every row, and imports as a service", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    add_file(from, MediaKind::Video, "v1.mp4", "Welcome loop", "video bytes");
    add_file(from, MediaKind::Image, "p1.png", "Bake sale", png_bytes(Qt::green));
    add_file(from, MediaKind::Image, "p2.png", "Picnic", png_bytes(Qt::blue));

    const auto service_id = from.library()->createService(QStringLiteral("Sunday 30 November"));
    REQUIRE(service_id > 0);
    auto* services = from.service_repo();
    const model::Song song{.title = "Test Song",
                           .lyrics = "---[Verse:1]---\nPraise to the Lord\nThe Almighty",
                           .verse_order = "v1"};
    auto song_data = song.to_json();
    song_data["stack_id"] = "lyrics";
    const auto song_row = services->add_item(service_id, model::k_item_type_song, song_data);
    (void)services->add_item(service_id, model::k_item_type_divider,
                             nlohmann::json{{"title", "Sermon"}, {"advance_ms", 12000}, {"play_next", true}});
    const model::WebPage page{.name = "Giving", .url = "https://example.org/give"};
    (void)services->add_item(service_id, model::k_item_type_web, model::web_item_data(page));
    const model::LiveSource stream{.kind = std::string(model::k_live_kind_stream), .name = "Stream",
                                   .url = "srt://host:9000?passphrase=secret"};
    (void)services->add_item(service_id, model::k_item_type_live, model::live_item_data(stream));
    const auto video_row = services->add_item(service_id, model::k_item_type_video,
                                              model::playback_item_data("v1.mp4", "Welcome loop", true));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p1.png", "Bake sale"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p2.png", "Picnic"));
    services->set_service_at(service_id, "2026-11-30T10:00:00");
    // Fades on its output, and on one the library no longer has.
    services->set_service_audio_fades(service_id, {{"src-main", {{"fade_in_ms", 500}}},
                                                   {"gone", {{"overlap_ms", 100}}}});
    // Its own timers go with it, and the library's do not. Two of one name can
    // come of two computers' edits: a clock finds the first.
    {
        seventhslide::db::TimerRepository timers(*from.open_library().database());
        for (auto timer : {model::Timer{.service_id = service_id, .name = "Sermon", .length_s = 2100},
                           model::Timer{.service_id = service_id, .name = "Welcome",
                                        .kind = model::TimerKind::Elapsed, .limit_s = 180},
                           model::Timer{.service_id = service_id, .name = "sermon"}, model::Timer{.name = "Doors"}}) {
            (void)timers.create(timer);
        }
    }
    // The song plays the video, and clears a stack each library has and one
    // that only this one does.
    {
        auto item = *services->get_item(song_row);
        model::set_actions(item, {model::PlayAction{video_row}, model::ClearAction{std::string(model::k_default_stack_id)},
                                  model::ClearAction{"lyrics"}});
        services->replace_item_data(song_row, item.data);
    }

    auto& exporter = *from.exporter();
    const auto file = out.path / "Sunday.zip";
    const auto exported = wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    CHECK(exported.value(QStringLiteral("count")).toInt() == 7);
    // Nothing was written to the library it left.
    CHECK(from.freeformLibrary()->repo()->list_items().empty());
    CHECK(services->list_items(service_id).size() == 7);
    CHECK(from.media_repo()->list_files(MediaKind::Image, false).size() == 2);

    {
        std::string refusal;
        const auto opened = seventhslide::exchange::open_freeform_file(file, refusal);
        REQUIRE(opened);
        REQUIRE(opened->package);
        REQUIRE(opened->rundown);
        const auto& rows = opened->rundown->rows;
        REQUIRE(rows.size() == 7);
        CHECK(rows[0].kind == model::ContentKind::Song);
        REQUIRE(rows[0].actions.size() == 3);
        CHECK(rows[0].actions[0].play == 4);
        CHECK(rows[0].actions[1].stack_id == model::k_default_stack_id);
        CHECK(rows[0].stack_id == "lyrics");
        CHECK(rows[3].data["url"] == "srt://host:9000?passphrase=secret");
        CHECK(opened->package->find(rows[4].file) != nullptr);
        CHECK(rows[5].file == "Media/06 Bake sale.png");
        CHECK(rows[6].file == "Media/07 Picnic.png");
        REQUIRE(opened->items.size() == 1);
        REQUIRE(opened->items[0].document);
        CHECK(opened->items[0].document->decks.size() == 1);
        CHECK(opened->rundown->audio_fades["src-main"] == nlohmann::json{{"fade_in_ms", 500}});
    }

    MediaFacade to;
    to.set_outputs({output(to, "dst-hd", "Projector", 1280, 720)});
    auto& import = *to.freeformImport();
    const auto summary = read_ok(import, file);
    const auto service = summary.value(QStringLiteral("service")).toMap();
    CHECK(service.value(QStringLiteral("rows")).toInt() == 7);
    CHECK_FALSE(service.value(QStringLiteral("notes")).toStringList().isEmpty());  // the stack "lyrics"

    const auto result = import_ok(
        import, import.importRead({{QStringLiteral("items"), QVariantList{0}},
                                   {QStringLiteral("mapping"), QStringList{"dst-hd"}},
                                   {QStringLiteral("addService"), true},
                                   {QStringLiteral("addItemsToLibrary"), false}}));
    const auto imported_id = result.value(QStringLiteral("serviceId")).toLongLong();
    REQUIRE(imported_id > 0);
    CHECK(to.freeformLibrary()->repo()->list_items().empty());

    const auto imported = to.service_repo()->get_service(imported_id);
    REQUIRE(imported);
    CHECK(imported->name == "Sunday 30 November");
    CHECK(imported->service_at == "2026-11-30T10:00:00");
    // Its fades went with its output, to the output chosen for it here.
    CHECK(imported->audio_fades == nlohmann::json{{"dst-hd", {{"fade_in_ms", 500}}}});
    // Settings and clocks have its timers at once.
    const auto timers = to.timers()->fieldsOfService(imported_id);
    REQUIRE(timers.size() == 2);
    CHECK(timers[0].toMap().value(QStringLiteral("name")) == QStringLiteral("Sermon"));
    CHECK(timers[0].toMap().value(QStringLiteral("lengthS")) == 2100);
    CHECK(timers[1].toMap().value(QStringLiteral("name")) == QStringLiteral("Welcome"));
    CHECK(timers[1].toMap().value(QStringLiteral("limitS")) == 180);
    CHECK(to.timers()->globalFields().isEmpty());
    const auto rows = to.service_repo()->list_items(imported_id);
    REQUIRE(rows.size() == 7);
    CHECK(rows[0].kind() == model::ContentKind::Freeform);
    CHECK(rows[1].kind() == model::ContentKind::Divider);
    CHECK(model::section_of(rows[1]) == model::Section{.advance_ms = 12000, .play_next = true});
    CHECK(rows[2].kind() == model::ContentKind::Web);
    CHECK(rows[3].kind() == model::ContentKind::Live);
    CHECK(rows[4].kind() == model::ContentKind::Video);
    CHECK(rows[5].kind() == model::ContentKind::Image);
    CHECK(rows[6].kind() == model::ContentKind::Image);
    // The stack this library does not have is left for the row's own.
    CHECK_FALSE(rows[0].data.contains("stack_id"));
    CHECK(model::actions_of(rows[0])
          == std::vector<model::Action>{model::PlayAction{*rows[4].item_id},
                                        model::ClearAction{std::string(model::k_default_stack_id)}});
    CHECK(rows[3].data["url"] == "srt://host:9000?passphrase=secret");

    // The video is the library's, in a folder named for the service.
    const auto video = rows[4].data["filename"].get<std::string>();
    CHECK(fs::exists(to.media_root() / "videos" / video));
    CHECK(rows[4].data["loop"] == true);
    const auto video_folders = to.media_repo()->folders(MediaKind::Video).children(std::nullopt);
    REQUIRE(video_folders.size() == 1);
    CHECK(video_folders[0].name == "Sunday 30 November");
    // The pictures too, in the rows' order.
    const auto folders = to.media_repo()->folders(MediaKind::Image).children(std::nullopt);
    REQUIRE(folders.size() == 1);
    CHECK(folders[0].name == "Sunday 30 November");
    const auto pictures = to.media_repo()->list_folder_items(MediaKind::Image, *folders[0].id);
    REQUIRE(pictures.size() == 2);
    CHECK(rows[5].data["filename"] == pictures[0].filename);
    CHECK(rows[6].data["filename"] == pictures[1].filename);
    // The song, as Freeform, on the output here.
    const auto doc = ff::load_document(rows[0].data["document"], "Test Song");
    REQUIRE(doc);
    REQUIRE(doc->decks.size() == 1);
    CHECK(doc->decks[0].output_id == "dst-hd");
    CHECK(doc->decks[0].canvas == seventhslide::geom::CanvasSize{1280, 720});
}

TEST_CASE("A package made elsewhere comes in with its own date or none, and no file the library does not take",
          "[freeform-files][app]")
{
    namespace ex = seventhslide::exchange;
    const seventhslide::test::TempDir out;
    write_file(out.path / "notes.txt", "some notes");
    ex::BundleSource source;
    source.outputs = {{"main", "Main", {1920, 1080}}};
    ex::Rundown rundown;
    rundown.name = "Sunday";
    // As it is written in the package, and as the service then has it.
    const auto [written, held_at] = GENERATE(table<std::string, std::string>({
        {"", ""},
        {"2026-13-40T10:00:00", ""},
        {"2026-11-30", "2026-11-30T00:00:00"},
        {"2026-11-30 10:00:00", "2026-11-30T10:00:00"},
    }));
    CAPTURE(written);
    rundown.service_at = written;
    ex::RundownRow picture;
    picture.kind = model::ContentKind::Image;
    picture.title = "Notes";
    picture.file = "Media/01 notes.txt";
    rundown.rows = {picture};
    source.rundown = rundown;
    REQUIRE(ex::write_bundle(source, out.path / "Sunday.ssfb", {}).ok);
    const auto file = out.path / "Sunday.zip";
    REQUIRE(ex::write_package(file, "Sunday.ssfb", out.path / "Sunday.ssfb",
                              {{"Media/01 notes.txt", out.path / "notes.txt"}}, {})
                .ok);

    MediaFacade to;
    auto& import = *to.freeformImport();
    read_ok(import, file);
    const auto result = import_ok(import, import.importRead({}));
    CHECK(result.value(QStringLiteral("notes")).toStringList()
          == QStringList{QStringLiteral("“01 notes.txt” is not a kind of file the library takes, so it is left out.")});
    const auto id = result.value(QStringLiteral("serviceId")).toLongLong();
    const auto service = to.service_repo()->get_service(id);
    REQUIRE(service);
    CHECK(service->service_at == held_at);
    const auto rows = to.service_repo()->list_items(id);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].data["filename"] == "");
}

TEST_CASE("A service row becomes the Freeform it plays as", "[freeform-files][app][session]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::layout::ApproxTextMeasurer measurer;
    const auto outputs = main_and_hall();
    const auto ctx = build_context(measurer, outputs);

    const model::Song song{
        .title = "Test Song",
        .lyrics = "---[Verse:1]---\nPraise to the Lord\n\n---[Verse:2]---\nO my soul praise Him",
        .verse_order = "v1 v2"};
    const model::ServiceItem song_row{.item_type = std::string(model::k_item_type_song), .data = song.to_json()};
    const auto from_song = seventhslide::session::freeform_from_service_item(song_row, ctx);
    REQUIRE(from_song);
    CHECK(from_song->name == "Test Song");
    REQUIRE(from_song->decks.size() == 2);
    // A slide for each that the row shows as stills.
    const auto stills = seventhslide::session::still_frames(song_row, ctx);
    CHECK(from_song->decks[0].slides.size() == stills[0].frames.size());

    const model::BiblePassage passage{
        .book = "John", .chapter = 3, .verse_start = 16, .verse_end = 17,
        .ref = "John 3:16-17",
        .verses = {{16, "For God so loved the world"}, {17, "For God sent not his Son"}}};
    const model::ServiceItem bible_row{
        .item_type = std::string(model::k_item_type_bible), .data = passage.to_json()};
    const auto from_bible = seventhslide::session::freeform_from_service_item(bible_row, ctx);
    REQUIRE(from_bible);
    CHECK_FALSE(from_bible->decks.empty());
    CHECK_FALSE(from_bible->cues.empty());

    // A Freeform row is the document it holds, named as the row is.
    const model::FreeformItem snapshot{.name = "Notices",
                                       .document = ff::make_document("", {"out-main"}).to_json()};
    const model::ServiceItem freeform_row{.item_type = std::string(model::k_item_type_freeform),
                                          .data = model::freeform_item_data(snapshot)};
    const auto from_freeform = seventhslide::session::freeform_from_service_item(freeform_row, ctx);
    REQUIRE(from_freeform);
    CHECK(from_freeform->name == "Notices");

    const model::ServiceItem divider{.item_type = std::string(model::k_item_type_divider),
                                     .data = {{"title", "Sermon"}}};
    CHECK_FALSE(seventhslide::session::freeform_from_service_item(divider, ctx));
}

TEST_CASE("A Freeform row with no name is called Untitled as it plays, in its package and in the rundown",
          "[freeform-files][app][session]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::layout::ApproxTextMeasurer measurer;
    const std::vector<model::OutputConfig> outputs{seventhslide::test::facade::make_main()};
    const auto ctx = build_context(measurer, outputs);

    // A document with no name of its own takes the row's.
    const auto document = ff::make_document("", {"out-main"}).to_json();
    const auto row_of = [&](nlohmann::json data) {
        return model::ServiceItem{.item_type = std::string(model::k_item_type_freeform),
                                  .data = std::move(data)};
    };
    const model::FreeformItem unnamed{.document = document};
    for (const auto& row : {row_of({{"document", document}}), row_of({{"name", ""}, {"document", document}}),
                            row_of({{"name", "<b> </b>"}, {"document", document}}),
                            row_of(model::freeform_item_data(unnamed))}) {
        CAPTURE(row.data.dump());
        CHECK(row.title() == "Untitled");
        const auto packed = seventhslide::session::freeform_from_service_item(row, ctx);
        REQUIRE(packed);
        CHECK(packed->name == "Untitled");
        seventhslide::session::StackRuntime stack;
        stack.apply_live_from_service_item(row, ctx);
        CHECK(stack.freeform().name == "Untitled");
        CHECK(stack.freeform().document.name == "Untitled");
    }

    // A named row keeps its name.
    const auto named = row_of({{"name", "Notices"}, {"document", document}});
    const auto packed_named = seventhslide::session::freeform_from_service_item(named, ctx);
    REQUIRE(packed_named);
    CHECK(packed_named->name == "Notices");
    seventhslide::session::StackRuntime stack;
    stack.apply_live_from_service_item(named, ctx);
    CHECK(stack.freeform().name == "Notices");
}

TEST_CASE("A package carries each kind of row, each file once, and a row whose file is not here",
          "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    add_file(from, MediaKind::Image, "p1.png", "Bake sale.png", png_bytes(Qt::green));  // a title with its extension
    add_file(from, MediaKind::Audio, "a1.mp3", "Offering", "sound bytes");

    const auto service_id = from.library()->createService(QStringLiteral("Evening"));
    auto* services = from.service_repo();
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p1.png", "Bake sale.png"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p1.png", "Again"));
    // The audio row's copy of its file's fades travels with it.
    auto offering = model::playback_item_data("a1.mp3", "Offering");
    offering[std::string(model::k_audio_fades_key)] = {{"fade_out_ms", 2500}};
    (void)services->add_item(service_id, model::k_item_type_audio, offering);
    (void)services->add_item(service_id, model::k_item_type_video, model::playback_item_data("gone.mp4", "Gone"));
    const model::BiblePassage passage{.book = "John", .chapter = 3, .verse_start = 16, .verse_end = 16,
                                      .ref = "John 3:16", .verses = {{16, "For God so loved the world"}}};
    (void)services->add_item(service_id, model::k_item_type_bible, passage.to_json());
    const model::FreeformItem snapshot{.name = "Welcome",
                                       .document = ff::make_document("Welcome", {"src-main"}).to_json()};
    (void)services->add_item(service_id, model::k_item_type_freeform, model::freeform_item_data(snapshot));

    auto& exporter = *from.exporter();
    const auto file = out.path / "Evening.zip";
    const auto exported = wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    CHECK(exported.value(QStringLiteral("count")).toInt() == 6);
    // The missing video is said.
    CHECK(exported.value(QStringLiteral("notes")).toStringList().join(QStringLiteral(" ")).contains(QStringLiteral("Gone")));

    std::string refusal;
    const auto opened = seventhslide::exchange::open_freeform_file(file, refusal);
    REQUIRE(opened);
    const auto& rows = opened->rundown->rows;
    REQUIRE(rows.size() == 6);
    CHECK(rows[0].file == rows[1].file);  // one file for both rows
    CHECK(rows[0].file == "Media/01 Bake sale.png");  // its extension once
    CHECK(rows[3].file.empty());            // the row goes without its file
    CHECK(rows[2].data.at("audio_fades") == nlohmann::json{{"fade_out_ms", 2500}});
    CHECK(opened->items.size() == 2);        // the Bible passage and the Freeform
    std::size_t media_entries = 0;
    for (const auto& e : opened->package->entries()) {
        media_entries += e.name.starts_with("Media/") ? 1 : 0;
    }
    CHECK(media_entries == 2);  // the picture and the audio

    // Into a library of another shape altogether: the media rows need no
    // output, so the service comes in with its items left out.
    MediaFacade to;
    to.set_outputs({output(to, "dst-square", "Square", 1080, 1080)});
    auto& import = *to.freeformImport();
    read_ok(import, file);
    const auto result = import_ok(
        import, import.importRead({{QStringLiteral("items"), QVariantList{}},
                                   {QStringLiteral("mapping"), QStringList{""}},
                                   {QStringLiteral("addService"), true},
                                   {QStringLiteral("addItemsToLibrary"), false}}));
    const auto imported = to.service_repo()->list_items(result.value(QStringLiteral("serviceId")).toLongLong());
    REQUIRE(imported.size() == 4);  // the two pictures, the audio, the video without its file
    CHECK(imported[0].data["filename"] == imported[1].data["filename"]);
    CHECK(imported[3].data["filename"] == "");
    CHECK(imported[2].data["audio_fades"] == nlohmann::json{{"fade_out_ms", 2500}});
    CHECK(result.value(QStringLiteral("notes")).toStringList().join(QStringLiteral(" ")).contains(QStringLiteral("John 3:16")));
    CHECK(to.media_repo()->list_files(MediaKind::Image, false).size() == 1);
}

TEST_CASE("A package leaves out a file whose name has a drive in it", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    // On Windows the name is a file on another drive; elsewhere it is a plain
    // file here, and is left out all the same.
#if !defined(_WIN32)
    write_file(from.media_root() / "images" / "D:x.png", png_bytes(Qt::red));
#endif
    const auto service_id = from.library()->createService(QStringLiteral("Evening"));
    auto* services = from.service_repo();
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("D:x.png", "Row"));
    const model::FreeformItem card{
        .name = "Card",
        .document = sample_document("Card", {"src-main"}, "D:x.png",
                                    seventhslide::test::k_fixture_sans)
                        .to_json()};
    (void)services->add_item(service_id, model::k_item_type_freeform, model::freeform_item_data(card));

    auto& exporter = *from.exporter();
    const auto file = out.path / "Evening.zip";
    const auto exported = wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    std::string refusal;
    const auto opened = seventhslide::exchange::open_freeform_file(file, refusal);
    INFO(refusal);
    REQUIRE(opened);
    REQUIRE(opened->rundown->rows.size() == 2);
    CHECK(opened->rundown->rows[0].file.empty());
    CHECK(opened->manifest.media.empty());
}

TEST_CASE("An import stopped, or whose library changes, leaves nothing", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    const seventhslide::test::TempDir other_root;
    MediaFacade facade;
    const auto root = facade.media_root();
    std::vector<std::string> ids;
    seventhslide::exchange::BundleSource source;
    for (const auto& oc : facade.library_show().session().outputs()) {
        ids.push_back(oc.id);
        source.outputs.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    write_file(out.path / "pic.png", png_bytes(Qt::yellow));
    source.items.push_back({"Welcome", {}, {}, sample_document("Welcome", ids, "pic.png", "Liberation Sans"), {}});
    source.media["pic.png"] = {out.path / "pic.png", "Sun", seventhslide::canvas::MediaRefKind::Picture};
    const auto file = out.path / "Welcome.ssff";
    REQUIRE(seventhslide::exchange::write_bundle(source, file, {}).ok);

    auto& import = *facade.freeformImport();
    const QVariantMap choices{{QStringLiteral("items"), QVariantList{0}},
                              {QStringLiteral("mapping"), QStringList{QString::fromStdString(ids.front())}}};
    const auto nothing_left = [&] {
        CHECK(facade.freeformLibrary()->repo()->list_items().empty());
        CHECK(facade.media_repo()->list_files(MediaKind::Image, false).empty());
        std::error_code ec;
        for (const auto& e : fs::recursive_directory_iterator(root / "images", ec)) {
            CHECK_FALSE(e.is_regular_file());  // no copy, staged or adopted
        }
        for (const auto& e : fs::recursive_directory_iterator(root / "freeform_media", ec)) {
            CHECK_FALSE(e.is_regular_file());  // nor an item's own
        }
    };

    // Stopped before it commits.
    read_ok(import, file);
    const auto stopped_id = import.importRead(choices);
    import.cancel();
    const auto stopped = wait_for_import(import, stopped_id);
    CHECK_FALSE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK(stopped.value(QStringLiteral("error")).toString().contains(QStringLiteral("stopped")));
    nothing_left();

    // The library's media folder changes before it commits.
    read_ok(import, file);
    const auto moved_id = import.importRead(choices);
    facade.set_media_root(other_root.path);
    const auto moved = wait_for_import(import, moved_id);
    CHECK_FALSE(moved.value(QStringLiteral("ok")).toBool());
    CHECK(moved.value(QStringLiteral("error")).toString().contains(QStringLiteral("library changed")));
    facade.set_media_root(root);
    nothing_left();
}

TEST_CASE("An import the library refuses takes back the library's files and the items' own",
          "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080)});
    add_file(from, MediaKind::Image, "row.png", "Row", png_bytes(Qt::green));
    add_file(from, MediaKind::Image, "own.png", "Own", png_bytes(Qt::blue));
    const auto service_id = from.library()->createService(QStringLiteral("Morning"));
    auto* services = from.service_repo();
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("row.png", "Row"));
    model::FreeformItem card;
    card.name = "Card";
    card.document = sample_document("Card", {"src-main"}, "own.png", "Liberation Sans").to_json();
    (void)services->add_item(service_id, model::k_item_type_freeform, model::freeform_item_data(card));
    auto& exporter = *from.exporter();
    const auto file = out.path / "Morning.zip";
    REQUIRE(wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)))
                .value(QStringLiteral("ok"))
                .toBool());

    MediaFacade to;
    to.set_outputs({output(to, "dst-main", "Main", 1920, 1080)});
    const auto files_under = [&](const char* folder) {
        std::size_t files = 0;
        std::error_code ec;
        for (const auto& e : fs::recursive_directory_iterator(to.media_root() / folder, ec)) {
            files += e.is_regular_file() ? 1 : 0;
        }
        return files;
    };
    auto& import = *to.freeformImport();
    const QVariantMap choices{{QStringLiteral("items"), QVariantList{0}},
                              {QStringLiteral("mapping"), QStringList{QStringLiteral("dst-main")}},
                              {QStringLiteral("addService"), true}};
    auto& db = *to.open_library().database();
    // Both files are in place by the time the items are written.
    db.exec("CREATE TEMP TRIGGER refuse BEFORE INSERT ON freeform_items "
            "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    read_ok(import, file);
    CHECK_FALSE(wait_for_import(import, import.importRead(choices)).value(QStringLiteral("ok")).toBool());
    CHECK(to.media_repo()->list_files(MediaKind::Image, false).empty());
    CHECK(files_under("images") == 0);
    CHECK(fs::is_empty(to.media_root() / "freeform_media"));  // the item's folder too

    // The same import, let in, brings one of each.
    db.exec("DROP TRIGGER refuse");
    read_ok(import, file);
    (void)import_ok(import, import.importRead(choices));
    CHECK(to.media_repo()->list_files(MediaKind::Image, false).size() == 1);
    CHECK(files_under("freeform_media") == 1);
}

TEST_CASE("An import keeps the library's own face in a slot it fills", "[freeform-files][app][font]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    add_fonts(from, {"SSFixtureSans-Regular.ttf", "SSFixtureSans-Bold.ttf"});
    std::vector<std::string> ids;
    for (const auto& oc : from.library_show().session().outputs()) {
        ids.push_back(oc.id);
    }
    model::FreeformItem item{
        .name = "Words",
        .document = sample_document("Words", ids, "", seventhslide::test::k_fixture_sans).to_json()};
    const auto item_id = from.freeformLibrary()->repo()->create_item(item);
    auto& exporter = *from.exporter();
    const auto file = out.path / "Words.ssff";
    REQUIRE(wait_for_export(exporter, exporter.exportFreeformFile(QVariantList{QVariant::fromValue<qint64>(item_id)},
                                                                  {}, url_of(file)))
                .value(QStringLiteral("ok"))
                .toBool());

    // The library it comes into has its own SSFixture Sans Regular: other bytes, one slot.
    MediaFacade to;
    const auto own_name = add_own_face(to, out.path);
    to.fonts()->refresh();

    auto& import = *to.freeformImport();
    const auto summary = read_ok(import, file);
    QStringList mapping;
    for (const auto& o : summary.value(QStringLiteral("outputs")).toList()) {
        mapping.push_back(o.toMap().value(QStringLiteral("suggested")).toString());
    }
    const auto result = import_ok(import, import.importRead({{QStringLiteral("items"), QVariantList{0}},
                                                             {QStringLiteral("mapping"), mapping}}));
    CHECK(result.value(QStringLiteral("notes")).toStringList().join(QStringLiteral(" ")).contains(QStringLiteral("kept")));
    seventhslide::db::FontRepository to_fonts(*to.open_library().database());
    REQUIRE(wait_until([&] { return to_fonts.list_family(seventhslide::test::k_fixture_sans).size() == 2; }));
    bool own_kept = false;
    for (const auto& face : to_fonts.list_family(seventhslide::test::k_fixture_sans)) {
        if (!face.bold) {
            own_kept = face.filename == own_name;
        }
    }
    CHECK(own_kept);
}

TEST_CASE("A package's files come in once a folder, in their rows' order", "[freeform-files][app]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    const auto green = png_bytes(Qt::green);
    const auto blue = png_bytes(Qt::blue);
    const auto red = png_bytes(Qt::red);
    add_file(from, MediaKind::Image, "p1.png", "p1.png", green);
    add_file(from, MediaKind::Image, "p2.png", "p2.png", green);  // the same bytes under another name
    add_file(from, MediaKind::Image, "p3.png", "p3.png", blue);
    add_file(from, MediaKind::Image, "p4.png", "p4.png", red);
    const auto service_id = from.library()->createService(QStringLiteral("Morning"));
    auto* services = from.service_repo();
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p1.png", "One"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p2.png", "Two"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p3.png", "Three"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p4.png", "Four"));
    (void)services->add_item(service_id, model::k_item_type_image, model::image_item_data("p1.png", "One again"));
    auto& exporter = *from.exporter();
    const auto file = out.path / "Morning.zip";
    REQUIRE(wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)))
                .value(QStringLiteral("ok"))
                .toBool());

    // The library it comes into has the red picture already, deleted from
    // it while something still showed it.
    MediaFacade to;
    add_file(to, MediaKind::Image, "own-red.png", "Red", red);
    to.media_repo()->set_file_visible(MediaKind::Image, "own-red.png", false);
    auto& import = *to.freeformImport();
    read_ok(import, file);
    const auto result = import_ok(import, import.importRead({{QStringLiteral("items"), QVariantList{}},
                                                             {QStringLiteral("mapping"), QStringList{}},
                                                             {QStringLiteral("addService"), true}}));
    const auto rows = to.service_repo()->list_items(result.value(QStringLiteral("serviceId")).toLongLong());
    REQUIRE(rows.size() == 5);
    // The two green pictures are one library file.
    const auto green_name = rows[0].data["filename"].get<std::string>();
    CHECK(rows[1].data["filename"] == green_name);
    CHECK(rows[4].data["filename"] == green_name);
    // Green, blue, then the library's own red: in the rows' order.
    const auto folders = to.media_repo()->folders(MediaKind::Image).children(std::nullopt);
    REQUIRE(folders.size() == 1);
    CHECK(folders[0].name == "Morning");
    const auto in_folder = to.media_repo()->list_folder_items(MediaKind::Image, *folders[0].id);
    REQUIRE(in_folder.size() == 3);
    CHECK(in_folder[0].filename == green_name);
    CHECK(rows[2].data["filename"] == in_folder[1].filename);
    CHECK(in_folder[2].filename == "own-red.png");
    CHECK(rows[3].data["filename"] == "own-red.png");
    // Green and blue new, red the library's, and in its library again.
    CHECK(to.media_repo()->list_files(MediaKind::Image, false).size() == 3);
    CHECK(to.media_repo()->get_file(MediaKind::Image, "own-red.png")->library_visible);
}

TEST_CASE("A font is kept by what its file is, whatever the file says of it", "[freeform-files][app][font]")
{
    const seventhslide::test::TempDir out;
    // A file whose manifest calls SSFixture Sans Regular "Zzz".
    seventhslide::exchange::BundleSource source;
    MediaFacade to;
    std::vector<std::string> ids;
    for (const auto& oc : to.library_show().session().outputs()) {
        ids.push_back(oc.id);
        source.outputs.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    source.items.push_back({"Words", {}, {}, sample_document("Words", ids, "", "Zzz"), {}});
    const seventhslide::db::LibraryFont claimed{.filename = "x.ttf", .display_name = "Zzz Regular",
                                                .family = "Zzz", .style = "Regular"};
    source.fonts.push_back({seventhslide::test::fixture_font("SSFixtureSans-Regular.ttf"), claimed});
    const auto file = out.path / "Words.ssff";
    REQUIRE(seventhslide::exchange::write_bundle(source, file, {}).ok);

    // The library has its own SSFixture Sans Regular: other bytes, that slot.
    const auto own_name = add_own_face(to, out.path);
    auto& import = *to.freeformImport();
    read_ok(import, file);
    const auto result = import_ok(
        import, import.importRead({{QStringLiteral("items"), QVariantList{0}},
                                   {QStringLiteral("mapping"), QStringList{QString::fromStdString(ids.front())}}}));
    CHECK(result.value(QStringLiteral("fonts")).toInt() == 1);  // handed to the font controller
    REQUIRE(wait_until([&] { return !to.fonts()->adding(); }));
    seventhslide::db::FontRepository to_fonts(*to.open_library().database());
    const auto faces = to_fonts.list_family(seventhslide::test::k_fixture_sans);
    REQUIRE(faces.size() == 1);
    CHECK(faces.front().filename == own_name);
    CHECK(to_fonts.list_family("Zzz").empty());
}

namespace {

/// A picture of four flat quarters, so where each part of it lands shows.
[[nodiscard]] std::string quarters_png(int w, int h, std::array<QColor, 4> colours)
{
    QImage image(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto quarter = (y < h / 2 ? 0 : 2) + (x < w / 2 ? 0 : 1);
            image.setPixelColor(x, y, colours[static_cast<std::size_t>(quarter)]);
        }
    }
    return png_of(image);
}

/// Every slide of ``source`` on output ``output_id``, as ``library`` paints
/// it when its outputs are ``outputs``.
[[nodiscard]] std::vector<QImage> paint_slides(SessionFacade& library,
                                               const seventhslide::session::StillSource& source,
                                               const std::vector<model::OutputConfig>& outputs,
                                               const std::string& output_id)
{
    auto& previews = library.previews();
    const auto ctx = build_context(previews.measurer(), outputs);
    auto stills = seventhslide::session::still_frames(source, ctx);
    const auto on = std::ranges::find(stills, output_id, &seventhslide::session::OutputStills::output_id);
    REQUIRE(on != stills.end());
    const auto* oc = model::find_output_by_id(outputs, output_id);
    REQUIRE(oc != nullptr);
    const auto canvas = model::output_canvas(*oc);
    std::vector<QImage> images;
    for (auto& frame : on->frames) {
        seventhslide::render::StillPaint still;
        still.frame = seventhslide::scene::share_frame(std::move(frame));
        still.size = QSize(canvas.width, canvas.height);
        still.cache = previews.image_cache();
        still.faces = &previews.measurer().faces();
        auto image = seventhslide::render::paint_still(still);
        REQUIRE_FALSE(image.isNull());
        images.push_back(image.convertToFormat(QImage::Format_ARGB32));
    }
    return images;
}

[[nodiscard]] std::vector<QImage> paint_slides(SessionFacade& library, const ff::Document& doc,
                                               const std::vector<model::OutputConfig>& outputs,
                                               const std::string& output_id)
{
    return paint_slides(library, seventhslide::session::LiveFreeformContent{doc.name, doc, std::nullopt}, outputs,
                        output_id);
}

/// The slides painted ``after`` are those painted ``before``, to the pixel.
void check_same_slides(const std::vector<QImage>& before, const std::vector<QImage>& after, std::string_view where)
{
    REQUIRE(after.size() == before.size());
    for (std::size_t s = 0; s < before.size(); ++s) {
        INFO(where << " slide " << s + 1 << ": the mean difference is "
                   << seventhslide::test::mean_abs_diff(before[s], after[s]));
        CHECK(after[s] == before[s]);
    }
}

[[nodiscard]] bool looks_like(QRgb px, const QColor& colour)
{
    return seventhslide::test::nearly_rgb(px, colour.red(), colour.green(), colour.blue(), 4);
}

/// Each picture's top-left quarter, which a sample inside its box shows.
const std::array<QColor, 4> k_back{QColor(20, 40, 90), QColor(30, 120, 130), QColor(60, 20, 70), QColor(10, 80, 40)};
const std::array<QColor, 4> k_photo{QColor(240, 140, 20), QColor(120, 40, 160), QColor(250, 250, 250),
                                    QColor(0, 0, 0)};
const std::array<QColor, 4> k_texture{QColor(40, 200, 60), QColor(240, 230, 40), QColor(200, 30, 30),
                                      QColor(30, 30, 200)};
const std::array<QColor, 4> k_poster{QColor(220, 20, 120), QColor(255, 255, 255), QColor(90, 90, 90),
                                     QColor(20, 220, 220)};

/// A document that names every kind of file and both styles of a library
/// font, laid out on each deck's own canvas: a slide over a picture, with a
/// picture, a video's poster, a shape filled with a picture and two lines of
/// text; and a slide of a colour, a turned shape and text that wraps.
[[nodiscard]] ff::Document pixel_document(const std::vector<model::OutputConfig>& outputs)
{
    std::vector<std::string> ids;
    for (const auto& oc : outputs) {
        ids.push_back(oc.id);
    }
    auto doc = ff::make_document("Pixels", ids);
    for (auto& deck : doc.decks) {
        deck.canvas = model::output_canvas(*model::find_output_by_id(outputs, deck.output_id));
        const double w = deck.canvas.width;
        const double h = deck.canvas.height;
        auto& first = deck.slides.front();
        first.background.kind = ff::SlideBackgroundKind::Image;
        first.background.image = "back.png";

        ff::Object photo;
        photo.type = ff::ObjectType::Image;
        photo.filename = "photo.png";
        photo.object_fit = "fill";
        photo.x = w * 0.05;
        photo.y = h * 0.1;
        photo.w = w * 0.3;
        photo.h = h * 0.3;

        ff::Object clip;
        clip.type = ff::ObjectType::Video;
        clip.filename = "clip.mp4";
        clip.video.poster = "poster.png";
        clip.object_fit = "fill";
        clip.x = w * 0.6;
        clip.y = h * 0.1;
        clip.w = w * 0.32;
        clip.h = h * 0.32;

        ff::Object shape;
        shape.type = ff::ObjectType::Shape;
        shape.shape_kind = seventhslide::geom::ShapeKind::Ellipse;
        shape.fill.kind = seventhslide::canvas::FillKind::Picture;
        shape.fill.picture.file = "texture.png";
        shape.fill.picture.fit = "fill";
        shape.line.color = "#ffffff";
        shape.line.width = 6;
        shape.x = w * 0.4;
        shape.y = h * 0.5;
        shape.w = h * 0.3;
        shape.h = h * 0.3;

        ff::Object words;
        words.type = ff::ObjectType::Text;
        words.text = "Welcome home, everyone";
        words.font_family = std::string(seventhslide::test::k_fixture_wide);
        words.font_size = 64;
        words.x = w * 0.05;
        words.y = h * 0.75;
        words.w = w * 0.9;
        words.h = h * 0.1;

        ff::Object heavy = words;
        heavy.text = "Sunday 30 November";
        heavy.bold = true;
        heavy.font_color = "#ffee00";
        heavy.text_align = "right";
        heavy.y = h * 0.86;

        first.objects = {photo, clip, shape, words, heavy};

        ff::Slide second;
        second.id = deck.output_id + "-second";
        second.background.kind = ff::SlideBackgroundKind::Color;
        second.background.color = "#203040";
        ff::Object block;
        block.type = ff::ObjectType::Shape;
        block.fill.color = "#c04020";
        block.line.color = "#f0f0f0";
        block.line.width = 4;
        block.rotation = 15;
        block.x = w * 0.1;
        block.y = h * 0.2;
        block.w = w * 0.25;
        block.h = h * 0.25;
        ff::Object wraps = words;
        wraps.text = "Praise to the Lord, the Almighty, the King of creation; O my soul, praise him";
        wraps.font_size = 56;
        wraps.y = h * 0.5;
        wraps.h = h * 0.4;
        wraps.italic = true;
        second.objects = {block, wraps};
        deck.slides.push_back(second);
    }
    return doc;
}

}  // namespace

TEST_CASE("An imported Freeform paints pixel for pixel as it did where it was made", "[freeform-files][app][pixels]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    const auto back = quarters_png(64, 36, k_back);
    const auto photo = quarters_png(40, 30, k_photo);
    const auto texture = quarters_png(16, 16, k_texture);
    const auto poster = quarters_png(32, 18, k_poster);

    // Where it is made: a 16:9 output and a 4:3 one, its files and a font of
    // two styles.
    from.set_outputs({output(from, "src-main", "Main", 1920, 1080), output(from, "src-stage", "Stage", 1024, 768)});
    for (const auto& [name, bytes] : {std::pair{"back.png", back}, std::pair{"photo.png", photo},
                                      std::pair{"texture.png", texture}, std::pair{"poster.png", poster}}) {
        add_file(from, MediaKind::Image, name, name, bytes);
    }
    add_file(from, MediaKind::Video, "clip.mp4", "Clip", "video bytes");
    add_fonts(from, {"SSFixtureWide-Regular.ttf", "SSFixtureWide-Bold.ttf"});
    from.fonts()->library_fonts_changed();
    const auto from_outputs = from.library_show().session().outputs();
    const auto made = pixel_document(from_outputs);
    model::FreeformItem item{.name = "Pixels", .document = made.to_json()};
    const auto id = from.freeformLibrary()->repo()->create_item(item);

    auto& exporter = *from.exporter();
    const auto exported = wait_for_export(
        exporter, exporter.exportFreeformFile(QVariantList{QVariant::fromValue<qint64>(id)}, QVariantList{},
                                              url_of(out.path / "Pixels")));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());
    CHECK(exported.value(QStringLiteral("notes")).toStringList().isEmpty());
    const auto file = out.path / "Pixels.ssff";
    REQUIRE(fs::exists(file));

    // Where it goes: other ids and names, outputs of both shapes and a smaller
    // 16:9 one; a picture of its own under the name the photo had, and the
    // background picture already, under another.
    MediaFacade to;
    to.set_outputs({output(to, "dst-front", "Front", 1920, 1080), output(to, "dst-side", "Side", 1024, 768),
                    output(to, "dst-small", "Small", 1280, 720)});
    add_file(to, MediaKind::Image, "photo.png", "Another photo", quarters_png(40, 30, k_texture));
    add_file(to, MediaKind::Image, "own-back.png", "Back", back);

    auto& import = *to.freeformImport();
    const auto bring = [&](const QStringList& mapping) {
        read_ok(import, file);
        const auto result = import_ok(import, import.importRead({{QStringLiteral("items"), QVariantList{0}},
                                                                 {QStringLiteral("mapping"), mapping}}));
        CHECK(result.value(QStringLiteral("notes")).toStringList().isEmpty());
    };
    bring({QStringLiteral("dst-front"), QStringLiteral("dst-side")});
    seventhslide::db::FontRepository to_fonts(*to.open_library().database());
    REQUIRE(wait_until([&] {
        return !to.fonts()->adding() && to_fonts.list_family(seventhslide::test::k_fixture_wide).size() == 2;
    }));
    auto items = to.freeformLibrary()->repo()->list_items();
    REQUIRE(items.size() == 1);
    const auto came = ff::load_document(items.front().document, "Pixels");
    REQUIRE(came);
    const auto to_outputs = to.library_show().session().outputs();

    // The library it was made in paints its pictures and its font: a sample
    // inside each box shows that picture's top-left quarter.
    const auto main_made = paint_slides(from, made, from_outputs, "src-main");
    REQUIRE(main_made.size() == 2);
    const auto& first = main_made[0];
    CHECK(looks_like(first.pixel(10, 10), k_back[0]));
    CHECK(looks_like(first.pixel(1920 * 5 / 100 + 20, 1080 / 10 + 20), k_photo[0]));
    CHECK(looks_like(first.pixel(1920 * 6 / 10 + 20, 1080 / 10 + 20), k_poster[0]));
    CHECK(looks_like(first.pixel(1920 * 4 / 10 + 1080 * 3 / 40, 1080 / 2 + 1080 * 3 / 40), k_texture[0]));
    {
        // Without its font and its files, it paints otherwise.
        MediaFacade bare;
        bare.set_outputs(from_outputs);
        const auto main_bare = paint_slides(bare, made, from_outputs, "src-main");
        REQUIRE(main_bare.size() == 2);
        CHECK(main_made[0] != main_bare[0]);
        CHECK(main_made[1] != main_bare[1]);  // the font alone
        // Each line of it, in the stand-in, is narrower.
        const auto ink_wide = [](const QImage& image, int top, int bottom) {
            int left = image.width();
            int right = -1;
            for (int y = top; y < bottom; ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const auto px = image.pixel(x, y);
                    if (qRed(px) > 200 && qGreen(px) > 200) {  // white and yellow words
                        left = std::min(left, x);
                        right = std::max(right, x);
                    }
                }
            }
            return right - left;
        };
        // "Welcome home, everyone", below the circle; "Sunday 30 November".
        CHECK(ink_wide(main_made[0], 1080 * 77 / 100, 1080 * 85 / 100)
              > ink_wide(main_bare[0], 1080 * 77 / 100, 1080 * 85 / 100) * 5 / 4);
        CHECK(ink_wide(main_made[0], 1080 * 88 / 100, 1080 * 95 / 100)
              > ink_wide(main_bare[0], 1080 * 88 / 100, 1080 * 95 / 100) * 5 / 4);
    }

    // Onto outputs of the same size: every slide, every pixel.
    for (const auto& [made_on, came_on] : {std::pair{"src-main", "dst-front"}, std::pair{"src-stage", "dst-side"}}) {
        const auto before = paint_slides(from, made, from_outputs, made_on);
        const auto after = paint_slides(to, *came, to_outputs, came_on);
        REQUIRE(before.size() == 2);
        check_same_slides(before, after, came_on);
    }

    // Onto a smaller output of its shape: as the library it was made in would
    // paint it, had its output been that size.
    bring({QStringLiteral("dst-small"), QString{}});
    items = to.freeformLibrary()->repo()->list_items();
    REQUIRE(items.size() == 2);
    const auto small_item = std::ranges::find_if(items, [](const model::FreeformItem& i) {
        const auto doc = ff::load_document(i.document, i.name);
        return doc && doc->decks.size() == 1 && doc->decks.front().output_id == "dst-small";
    });
    REQUIRE(small_item != items.end());
    const auto small = ff::load_document(small_item->document, "Pixels");
    REQUIRE(small);
    auto from_small = from_outputs;
    from_small.front().canvas_width = 1280;
    from_small.front().canvas_height = 720;
    const auto before = paint_slides(from, made, from_small, "src-main");
    const auto after = paint_slides(to, *small, to_outputs, "dst-small");
    REQUIRE(before.size() == 2);
    check_same_slides(before, after, "dst-small");
}

TEST_CASE("A song or passage in a package paints, imported, as it played in its service",
          "[freeform-files][app][pixels]")
{
    const seventhslide::test::TempDir out;
    MediaFacade from;
    const auto dawn = quarters_png(64, 36, k_back);

    // Where it is made: songs and passages on Main in the wide font, over a
    // picture their background theme owns.
    auto main = output(from, "src-main", "Main", 1920, 1080);
    main.song_themes = {model::ThemeEntry{
        "wide-song", "Wide",
        seventhslide::test::flat_style({{"font_family", std::string(seventhslide::test::k_fixture_wide)},
                                        {"font_size", 72},
                                        {"font_color", "#ffffff"}})}};
    main.bible_themes = {model::ThemeEntry{
        "wide-verse", "Wide verse",
        seventhslide::test::flat_style({{"font_family", std::string(seventhslide::test::k_fixture_wide)},
                                        {"font_size", 60},
                                        {"font_color", "#ffee00"}})}};
    main.bg_themes = {model::ThemeEntry{
        "dawn", "Dawn",
        nlohmann::json{{"background_type", "image"}, {"background_image", "/static/theme_backgrounds/dawn.png"}}}};
    main.category_defaults = {{"song", {{"theme", "wide-song"}, {"bg", "dawn"}}},
                              {"bible", {{"theme", "wide-verse"}, {"bg", "dawn"}}}};
    from.set_outputs({main});
    write_file(from.media_root() / "theme_backgrounds" / "dawn.png", dawn);
    add_fonts(from, {"SSFixtureWide-Regular.ttf", "SSFixtureWide-Bold.ttf"});
    from.fonts()->library_fonts_changed();

    const auto service_id = from.library()->createService(QStringLiteral("Sunday 30 November"));
    REQUIRE(service_id > 0);
    auto* services = from.service_repo();
    const model::Song song{
        .title = "Praise to the Lord",
        .lyrics = "---[Verse:1]---\nPraise to the Lord, the Almighty\nThe King of creation\n\n"
                  "---[Chorus:1]---\nO my soul, praise him\nFor he is thy health and salvation",
        .verse_order = "v1 c1 v1"};
    (void)services->add_item(service_id, model::k_item_type_song, song.to_json());
    const model::BiblePassage passage{
        .book = "John", .chapter = 3, .verse_start = 16, .verse_end = 17,
        .ref = "John 3:16-17",
        .verses = {{16, "For God so loved the world, that he gave his only begotten Son"},
                   {17, "For God sent not his Son into the world to condemn the world"}}};
    (void)services->add_item(service_id, model::k_item_type_bible, passage.to_json());
    const auto played = services->list_items(service_id);
    REQUIRE(played.size() == 2);

    auto& exporter = *from.exporter();
    const auto file = out.path / "Sunday.zip";
    const auto exported = wait_for_export(exporter, exporter.exportServicePackage(service_id, {}, url_of(file)));
    INFO(exported.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(exported.value(QStringLiteral("ok")).toBool());

    // Where it goes: an output of that size by another id and name, and no
    // themes or font of its own.
    MediaFacade to;
    to.set_outputs({output(to, "dst-front", "Front", 1920, 1080)});
    auto& import = *to.freeformImport();
    read_ok(import, file);
    const auto result = import_ok(
        import, import.importRead({{QStringLiteral("items"), QVariantList{0, 1}},
                                   {QStringLiteral("mapping"), QStringList{"dst-front"}},
                                   {QStringLiteral("addService"), true},
                                   {QStringLiteral("addItemsToLibrary"), false}}));
    seventhslide::db::FontRepository to_fonts(*to.open_library().database());
    REQUIRE(wait_until([&] {
        return !to.fonts()->adding() && to_fonts.list_family(seventhslide::test::k_fixture_wide).size() == 2;
    }));
    const auto rows = to.service_repo()->list_items(result.value(QStringLiteral("serviceId")).toLongLong());
    REQUIRE(rows.size() == 2);

    const auto from_outputs = from.library_show().session().outputs();
    const auto to_outputs = to.library_show().session().outputs();
    for (std::size_t r = 0; r < rows.size(); ++r) {
        CHECK(rows[r].kind() == model::ContentKind::Freeform);
        // The theme's picture is the row's document's own now, not the
        // library's: a service's copy with no item has an owner of its own.
        const auto doc = ff::load_document(rows[r].data["document"], "row");
        REQUIRE(doc);
        REQUIRE(doc->decks.size() == 1);
        for (const auto& slide : doc->decks[0].slides) {
            CHECK(slide.background.kind == ff::SlideBackgroundKind::Image);
            const auto own = ff::own_media_of(slide.background.image);
            REQUIRE(own);
            CHECK(fs::exists(ff::own_media_path(to.media_root(), *own)));
            CHECK(ff::own_media_title(own->name) == "Background.png");
        }
        CHECK(to.media_repo()->list_files(MediaKind::Image, false).empty());
        const auto before = paint_slides(from, played[r], from_outputs, "src-main");
        const auto after = paint_slides(to, rows[r], to_outputs, "dst-front");
        REQUIRE(before.size() >= 2);
        CHECK(looks_like(before[0].pixel(10, 10), k_back[0]));
        CHECK(seventhslide::test::count_ink_in(before[0], QRect(0, 0, 1920, 1080), 230) > 0);
        check_same_slides(before, after, "row " + std::to_string(r + 1));
    }
}
