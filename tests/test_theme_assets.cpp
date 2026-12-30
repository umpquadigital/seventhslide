// Theme background files are copied off the GUI thread.

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "refusals.hpp"
#include "media_import_helpers.hpp"
#include "qvariant_json.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>

#include <filesystem>
#include <optional>
#include <string>

using seventhslide::app::OutputSettingsController;
using seventhslide::app::SessionFacade;
using seventhslide::app::ThemeController;
using seventhslide::test::DiskFacade;
using seventhslide::test::files_in;
using seventhslide::test::first_output_id;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::url_of;
using seventhslide::test::write_filler_file;
namespace fs = std::filesystem;
using seventhslide::app::refusal;

namespace {

const QString k_bg = QStringLiteral("bg");

QString first_bg_theme(ThemeController& themes, const QString& output)
{
    const auto list = themes.list(output, k_bg);
    REQUIRE_FALSE(list.isEmpty());
    return list.front().toMap().value(QStringLiteral("id")).toString();
}

/// Run the event loop until ``request_id`` reports; its error.
QString wait_for_upload(ThemeController& themes, qint64 request_id)
{
    return seventhslide::test::wait_for_reply<QString>(themes, &ThemeController::assetUploadFinished, request_id,
                                                       30000);
}

/// Have every save of the outputs refused part-way (``refuse``), or taken
/// again. A save refused meanwhile leaves no transaction open.
void refuse_saves(SessionFacade& facade, bool refuse)
{
    auto* db = facade.open_library().database();
    REQUIRE(db->transaction_depth() == 0);
    db->exec(refuse ? "CREATE TEMP TRIGGER refuse_saves BEFORE INSERT ON outputs "
                      "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END"
                    : "DROP TRIGGER refuse_saves");
}

/// A library on disk, its themes and the folder of their files. The functions
/// work on the background themes of ``output``, the first until a test sets
/// another.
struct ThemeAssets {
    const seventhslide::test::TempDir dir;
    DiskFacade facade{dir.path};
    ThemeController& themes = *facade.library_show().themes();
    const fs::path assets = seventhslide::theme::theme_assets_dir(facade.media_root());
    QString output = first_output_id(facade);

    [[nodiscard]] fs::path owned_file(const QString& url) const
    {
        return assets / fs::path(url.toStdString()).filename();
    }

    [[nodiscard]] QString bg_image(const QString& theme_id) const
    {
        return themes.theme_map(output, k_bg, theme_id)
            .value(QStringLiteral("style"))
            .toMap()
            .value(QStringLiteral("background_image"))
            .toString();
    }

    QString new_bg_theme(const QString& name)
    {
        const auto id = themes.create(output, k_bg, name).value(QStringLiteral("id")).toString();
        REQUIRE_FALSE(id.isEmpty());
        return id;
    }

    /// Write a file of ``bytes`` at ``src`` and make it the theme's background.
    void give_background(const QString& theme_id, const fs::path& src, std::size_t bytes)
    {
        write_filler_file(src, bytes, 'b');
        REQUIRE(wait_for_upload(themes, themes.upload_asset(output, theme_id, k_bg, url_of(src))).isEmpty());
    }

    /// The background picture theme ``theme_id`` has in the outputs as saved;
    /// nothing when the saved outputs have no such theme.
    std::optional<std::string> stored_bg_image(const QString& theme_id)
    {
        const auto outputs = facade.open_library().config()->load_outputs();
        const auto* oc = seventhslide::model::find_output_by_id(outputs, output.toStdString());
        const auto* theme = oc != nullptr ? seventhslide::theme::find_theme(
                                                *oc, seventhslide::theme::ThemeKind::Bg,
                                                theme_id.toStdString())
                                          : nullptr;
        if (theme == nullptr) {
            return std::nullopt;
        }
        return seventhslide::theme::theme_asset_url(*theme, "bg");
    }
};

}  // namespace

TEST_CASE_METHOD(ThemeAssets, "A theme background upload copies off the GUI thread", "[app][theme][import]")
{
    const auto theme_id = first_bg_theme(themes, output);
    const auto before = bg_image(theme_id);
    const auto src = dir.path / "loop.png";
    write_filler_file(src, 2u * 1024u * 1024u, 'b');

    const auto id = themes.upload_asset(output, theme_id, k_bg, url_of(src));

    // Nothing about the theme changes until the copy is in place.
    REQUIRE(id > 0);
    REQUIRE(themes.copyingAsset());
    REQUIRE(bg_image(theme_id) == before);

    REQUIRE(wait_for_upload(themes, id).isEmpty());
    const auto url = bg_image(theme_id);
    REQUIRE(url.startsWith(QStringLiteral("/static/theme_backgrounds/")));
    REQUIRE(fs::file_size(owned_file(url)) == 2u * 1024u * 1024u);
    REQUIRE_FALSE(themes.copyingAsset());
    // Only the owned file: no staging file left behind.
    REQUIRE(files_in(assets).size() == 1);
}

TEST_CASE_METHOD(ThemeAssets, "An upload refused before copying still reports from the event loop",
                 "[app][theme][import]")
{
    QSignalSpy finished(&themes, &ThemeController::assetUploadFinished);

    const auto bad_slot = themes.upload_asset(output, first_bg_theme(themes, output),
                                             QStringLiteral("nope"), url_of(dir.path / "x.png"));
    const auto no_theme = themes.upload_asset(output, QStringLiteral("missing"), k_bg,
                                             url_of(dir.path / "x.png"));
    const auto no_file = themes.upload_asset(output, first_bg_theme(themes, output), k_bg,
                                            url_of(dir.path / "missing.png"));
    REQUIRE(finished.isEmpty());

    REQUIRE(QTest::qWaitFor([&] { return finished.size() >= 3; }, 30000));
    QTest::qWait(20);
    REQUIRE(finished.size() == 3);
    const auto error_of = [&](qint64 id) {
        for (const auto& args : finished) {
            if (args.at(0).toLongLong() == id) {
                return args.at(1).toString();
            }
        }
        return QStringLiteral("<no report>");
    };
    REQUIRE(error_of(bad_slot) == refusal::unknown_asset_slot());
    REQUIRE(error_of(no_theme) == refusal::theme_gone());
    // Shown alone, so a sentence that names the file.
    REQUIRE(error_of(no_file) == QStringLiteral("“missing.png”: the file could not be found."));
}

TEST_CASE_METHOD(ThemeAssets, "An upload to a theme deleted while it copied leaves nothing", "[app][theme][import]")
{
    const auto theme_id = new_bg_theme(QStringLiteral("Doomed"));
    const auto src = dir.path / "bg.png";
    write_filler_file(src, 1000, 'b');

    const auto id = themes.upload_asset(output, theme_id, k_bg, url_of(src));
    REQUIRE(themes.remove(output, k_bg, theme_id).isEmpty());

    REQUIRE(wait_for_upload(themes, id) == refusal::theme_gone());
    REQUIRE(files_in(assets).empty());
}

TEST_CASE("Switching library stops a theme background upload", "[app][theme][import]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Other")).isEmpty());
    auto& themes = *facade.library_show().themes();
    const auto old_dir = seventhslide::theme::theme_assets_dir(facade.media_root());
    const auto src = dir.path / "loop.mp4";
    write_filler_file(src, 32u * 1024u * 1024u, 'b');

    const auto output = first_output_id(facade);
    const auto id = themes.upload_asset(output, first_bg_theme(themes, output),
                                       QStringLiteral("bg_video"), url_of(src));
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("other")).isEmpty());

    REQUIRE(wait_for_upload(themes, id)
            == QStringLiteral("“loop.mp4”: the library was closed before the file was copied in."));
    REQUIRE(files_in(old_dir).empty());
    REQUIRE_FALSE(themes.copyingAsset());
}

TEST_CASE_METHOD(ThemeAssets, "A duplicated theme gets its own background file at once", "[app][theme][import]")
{
    const auto original = first_bg_theme(themes, output);
    give_background(original, dir.path / "bg.png", 4u * 1024u * 1024u);
    const auto original_url = bg_image(original);

    const auto copy = themes.create(output, k_bg, QStringLiteral("Copy"), {}, {}, original);

    // No copy is queued: the file is linked before create returns.
    REQUIRE_FALSE(themes.copyingAsset());
    const auto copy_id = copy.value(QStringLiteral("id")).toString();
    CHECK(copy == themes.theme_map(output, k_bg, copy_id));
    const auto copy_url = bg_image(copy_id);
    REQUIRE(copy_url.startsWith(QStringLiteral("/static/theme_backgrounds/")));
    REQUIRE(copy_url != original_url);
    const auto copy_file = owned_file(copy_url);
    REQUIRE(fs::file_size(copy_file) == 4u * 1024u * 1024u);

    // Deleting the original leaves the copy's background in place.
    REQUIRE(themes.remove(output, k_bg, original).isEmpty());
    REQUIRE_FALSE(fs::exists(owned_file(original_url)));
    REQUIRE(fs::file_size(copy_file) == 4u * 1024u * 1024u);
}

TEST_CASE_METHOD(ThemeAssets, "A theme waits for a background it would share that is on its way",
                 "[app][theme][import]")
{
    const auto original = first_bg_theme(themes, output);
    give_background(original, dir.path / "bg.png", 1024);
    const auto original_url = bg_image(original);
    const auto plain = new_bg_theme(QStringLiteral("Plain"));

    // The original's row came from another computer ahead of its file.
    const auto file = owned_file(original_url);
    const auto aside = dir.path / "aside.png";
    fs::rename(file, aside);
    const auto path = "theme_backgrounds/" + file.filename().string();
    using seventhslide::app::FileArrival;
    facade.media()->set_arrivals({{path, {FileArrival::State::Downloading, 10, 1024}}});
    const auto count = [&] { return themes.list(output, k_bg).size(); };
    const auto before = count();

    // A copy of it is refused, and nothing is added.
    const auto copy = themes.create(output, k_bg, QStringLiteral("Copy"), {}, {}, original);
    CHECK(copy.value(QStringLiteral("error")).toString().contains(QStringLiteral("on its way")));
    CHECK(count() == before);
    // So is another theme taking it up, which is left as it was.
    auto style = themes.theme_map(output, k_bg, plain).value(QStringLiteral("style")).toMap();
    style.insert(QStringLiteral("background_image"), original_url);
    style.insert(QStringLiteral("background_type"), QStringLiteral("image"));
    CHECK(themes.update_theme(output, k_bg, plain, QStringLiteral("Plain"), seventhslide::app::to_json(QVariant(style)), {})
              .contains(QStringLiteral("on its way")));
    CHECK(bg_image(plain) != original_url);
    // Its own file it may be edited with.
    auto own = themes.theme_map(output, k_bg, original).value(QStringLiteral("style")).toMap();
    CHECK(themes.update_theme(output, k_bg, original, QStringLiteral("Renamed"), seventhslide::app::to_json(QVariant(own)), {}).isEmpty());

    // On no computer connected: nothing to wait for, so it is shared as before,
    // and may be edited after.
    facade.media()->set_arrivals({{path, {FileArrival::State::Nowhere, 0, 1024}}});
    CHECK(themes.update_theme(output, k_bg, plain, QStringLiteral("Plain"), seventhslide::app::to_json(QVariant(style)), {}).isEmpty());
    CHECK(bg_image(plain) == original_url);
    facade.media()->set_arrivals({{path, {FileArrival::State::Queued, 0, 1024}}});
    CHECK(themes.update_theme(output, k_bg, plain, QStringLiteral("Still plain"), seventhslide::app::to_json(QVariant(style)), {})
              .isEmpty());

    // Once it is here, a copy gets its own, before sync has looked again.
    fs::rename(aside, file);
    facade.media()->set_arrivals({{path, {FileArrival::State::Downloading, 1024, 1024}}});
    const auto later = themes.create(output, k_bg, QStringLiteral("Copy"), {}, {}, original);
    CHECK(later.value(QStringLiteral("error")).toString().isEmpty());
    const auto later_url = bg_image(later.value(QStringLiteral("id")).toString());
    CHECK(later_url.startsWith(QStringLiteral("/static/theme_backgrounds/")));
    CHECK(later_url != original_url);
}

TEST_CASE_METHOD(ThemeAssets, "A deleted background theme's files go only once the outputs are saved",
                 "[app][theme][import]")
{
    const auto theme_id = new_bg_theme(QStringLiteral("Doomed"));
    give_background(theme_id, dir.path / "bg.png", 1000);
    const auto url = bg_image(theme_id);
    const auto file = owned_file(url);
    REQUIRE(fs::is_regular_file(file));
    QSignalSpy rebuilt(&themes, &ThemeController::outputsEdited);

    // The outputs cannot be saved: the theme and its file stay.
    refuse_saves(facade, true);
    CHECK_FALSE(themes.remove(output, k_bg, theme_id).isEmpty());
    refuse_saves(facade, false);
    CHECK(fs::is_regular_file(file));
    CHECK(bg_image(theme_id) == url);
    CHECK(stored_bg_image(theme_id) == url.toStdString());
    CHECK(rebuilt.count() == 0);

    // Saved without it, its file goes, and what is live is rebuilt once.
    REQUIRE(themes.remove(output, k_bg, theme_id).isEmpty());
    CHECK_FALSE(fs::exists(file));
    CHECK(themes.theme_map(output, k_bg, theme_id).isEmpty());
    CHECK_FALSE(stored_bg_image(theme_id).has_value());
    CHECK(rebuilt.count() == 1);
}

TEST_CASE_METHOD(ThemeAssets, "A theme's replaced picture goes only once the outputs are saved",
                 "[app][theme][import]")
{
    const auto theme_id = new_bg_theme(QStringLiteral("Pictured"));
    give_background(theme_id, dir.path / "first.png", 1000);
    const auto url = bg_image(theme_id);
    const auto file = owned_file(url);
    REQUIRE(fs::is_regular_file(file));
    const auto files_before = files_in(assets).size();
    const auto second = dir.path / "second.png";
    write_filler_file(second, 2000, 'b');
    QSignalSpy rebuilt(&themes, &ThemeController::outputsEdited);

    // The outputs cannot be saved: the theme keeps its picture and its file,
    // and the new file is not kept.
    refuse_saves(facade, true);
    CHECK_FALSE(
        wait_for_upload(themes, themes.upload_asset(output, theme_id, k_bg, url_of(second)))
            .isEmpty());
    refuse_saves(facade, false);
    CHECK(bg_image(theme_id) == url);
    CHECK(fs::is_regular_file(file));
    CHECK(files_in(assets).size() == files_before);
    CHECK(stored_bg_image(theme_id) == url.toStdString());
    CHECK(rebuilt.count() == 0);

    // Saved with the new picture, the old file goes, and what is live is
    // rebuilt once.
    give_background(theme_id, second, 2000);
    const auto replaced = bg_image(theme_id);
    CHECK(replaced != url);
    CHECK(fs::file_size(owned_file(replaced)) == 2000);
    CHECK_FALSE(fs::exists(file));
    CHECK(stored_bg_image(theme_id) == replaced.toStdString());
    CHECK(rebuilt.count() == 1);
}

TEST_CASE_METHOD(ThemeAssets, "A theme's background changed by an edit goes only once the outputs are saved",
                 "[app][theme][import]")
{
    // Two themes, each with a picture of its own.
    const auto edited = new_bg_theme(QStringLiteral("Edited"));
    give_background(edited, dir.path / "Edited.png", 1000);
    const auto other = new_bg_theme(QStringLiteral("Other"));
    give_background(other, dir.path / "Other.png", 2000);
    const auto url = bg_image(edited);
    const auto file = owned_file(url);
    const auto other_file = owned_file(bg_image(other));
    const auto files_before = files_in(assets).size();
    // The edit points it at the other theme's picture, which it gets a file
    // of its own for; its own picture is then no longer named.
    auto style = themes.theme_map(output, k_bg, edited).value(QStringLiteral("style")).toMap();
    style.insert(QStringLiteral("background_image"), bg_image(other));
    const auto edit = [&] {
        return themes.update_theme(output, k_bg, edited, QStringLiteral("Edited"),
                                   seventhslide::app::to_json(QVariant(style)), {});
    };
    QSignalSpy rebuilt(&themes, &ThemeController::outputsEdited);

    // The outputs cannot be saved: the theme keeps its picture and its file,
    // and the file made for the new one is not kept.
    refuse_saves(facade, true);
    CHECK_FALSE(edit().isEmpty());
    refuse_saves(facade, false);
    CHECK(bg_image(edited) == url);
    CHECK(fs::is_regular_file(file));
    CHECK(files_in(assets).size() == files_before);
    CHECK(stored_bg_image(edited) == url.toStdString());
    CHECK(rebuilt.count() == 0);

    // Saved: it has its own copy of the other picture, its old file goes,
    // and the other theme's stays.
    REQUIRE(edit().isEmpty());
    const auto now = bg_image(edited);
    CHECK(now != url);
    CHECK(fs::file_size(owned_file(now)) == 2000);
    CHECK_FALSE(fs::exists(file));
    CHECK(fs::file_size(other_file) == 2000);
    CHECK(stored_bg_image(edited) == now.toStdString());
    CHECK(rebuilt.count() == 1);
}

TEST_CASE_METHOD(ThemeAssets, "A theme's background file stays while a copy of the theme still shows it",
                 "[app][theme][import]")
{
    const auto original = new_bg_theme(QStringLiteral("Original"));
    give_background(original, dir.path / "bg.png", 1000);
    const auto url = bg_image(original);
    const auto file = owned_file(url);
    // Its file away as it is duplicated, the copy gets none of its own.
    fs::rename(file, dir.path / "aside.png");
    const auto copy = themes.create(output, k_bg, QStringLiteral("Copy"), {}, {}, original);
    fs::rename(dir.path / "aside.png", file);
    REQUIRE(bg_image(copy.value(QStringLiteral("id")).toString()) == url);

    SECTION("the theme deleted")
    {
        REQUIRE(themes.remove(output, k_bg, original).isEmpty());
    }
    SECTION("its background taken off")
    {
        REQUIRE(themes.update_theme(output, k_bg, original, QStringLiteral("Original"), {}, {}).isEmpty());
    }
    CHECK(fs::exists(file));
}

TEST_CASE_METHOD(ThemeAssets, "A theme made while the outputs cannot be saved leaves no file", "[app][theme][import]")
{
    const auto original = first_bg_theme(themes, output);
    give_background(original, dir.path / "bg.png", 1000);
    const auto files_before = files_in(assets).size();
    const auto themes_before = themes.list(output, k_bg).size();

    // A copy of it would get a file of its own; not saved, it gets neither.
    refuse_saves(facade, true);
    const auto copy = themes.create(output, k_bg, QStringLiteral("Copy"), {}, {}, original);
    refuse_saves(facade, false);
    CHECK(copy.contains(QStringLiteral("error")));
    CHECK(themes.list(output, k_bg).size() == themes_before);
    CHECK(files_in(assets).size() == files_before);
}

TEST_CASE_METHOD(ThemeAssets, "A deleted output's theme files go only once the outputs are saved",
                 "[app][theme][import]")
{
    auto& settings = *facade.library_show().outputSettings();
    output = settings.createOutput(QStringLiteral("Stage")).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(output.isEmpty());
    const auto theme_id = new_bg_theme(QStringLiteral("Stage picture"));
    give_background(theme_id, dir.path / "bg.png", 1000);
    const auto url = bg_image(theme_id);
    const auto file = owned_file(url);
    REQUIRE(fs::is_regular_file(file));
    QSignalSpy rebuilt(&settings, &OutputSettingsController::outputsEdited);

    // The outputs cannot be saved: the output, its theme and its file stay.
    refuse_saves(facade, true);
    CHECK_FALSE(settings.deleteOutput(output).isEmpty());
    refuse_saves(facade, false);
    CHECK(fs::is_regular_file(file));
    CHECK(bg_image(theme_id) == url);
    CHECK(stored_bg_image(theme_id) == url.toStdString());
    CHECK(rebuilt.count() == 0);

    // Saved without it, its theme's file goes, and what is live is rebuilt
    // once.
    REQUIRE(settings.deleteOutput(output).isEmpty());
    CHECK_FALSE(fs::exists(file));
    CHECK(settings.getOutputSettings(output).isEmpty());
    const auto stored = facade.open_library().config()->load_outputs();
    CHECK(seventhslide::model::find_output_by_id(stored, output.toStdString()) == nullptr);
    CHECK(rebuilt.count() == 1);
}

TEST_CASE_METHOD(ThemeAssets, "The second of two outputs with one name goes with its own theme files only",
                 "[app][theme][import]")
{
    auto& show = facade.library_show();
    const auto kept_theme = new_bg_theme(QStringLiteral("Kept"));
    give_background(kept_theme, dir.path / "kept.png", 1000);
    const auto kept = owned_file(bg_image(kept_theme));

    output = show.outputSettings()->createOutput(QStringLiteral("Side")).value(QStringLiteral("id")).toString();
    // As when two computers each added one.
    show.session().outputs().back().name = show.session().outputs().front().name;
    facade.open_library().config()->save_outputs(show.session().outputs());
    const auto theme_id = new_bg_theme(QStringLiteral("Going"));
    give_background(theme_id, dir.path / "going.png", 1000);
    const auto going = owned_file(bg_image(theme_id));
    REQUIRE(fs::is_regular_file(going));

    REQUIRE(show.outputSettings()->deleteOutput(output).isEmpty());
    CHECK_FALSE(fs::exists(going));
    CHECK(fs::is_regular_file(kept));
}
