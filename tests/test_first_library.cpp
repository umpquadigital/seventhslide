// The outputs and stacks an install's first library starts with.

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "fixture_files.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/theme/theme_library.hpp>

#include <QString>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using seventhslide::app::SessionFacade;
using seventhslide::test::TempDir;

namespace fs = std::filesystem;
namespace model = seventhslide::model;
namespace theme = seventhslide::theme;

namespace {

/// packaging/default_outputs in the source tree: what the program is built with.
[[nodiscard]] fs::path source_outputs_dir()
{
    return seventhslide::test::fixtures_dir("..") / "packaging" / "default_outputs";
}

/// The app started on ``data_dir``, shipping the outputs in ``shipped``.
struct Started : private seventhslide::test::QtBootstrap, SessionFacade {
    explicit Started(const fs::path& data_dir, const fs::path& shipped = source_outputs_dir())
    {
        library_setup().set_default_outputs_dir(QString::fromStdString(shipped.string()));
        REQUIRE(init_libraries(data_dir));
    }

    [[nodiscard]] const std::vector<model::OutputConfig>& outputs()
    {
        return library_show().session().outputs();
    }
    [[nodiscard]] fs::path pictures_dir()
    {
        return theme::theme_assets_dir(open_library().media_root());
    }
};

[[nodiscard]] std::vector<std::string> names(const std::vector<model::OutputConfig>& outputs)
{
    std::vector<std::string> out;
    for (const auto& oc : outputs) {
        out.push_back(oc.name);
    }
    return out;
}

/// The name of ``oc``'s default theme of ``kind``.
[[nodiscard]] std::string default_theme(const model::OutputConfig& oc, theme::ThemeKind kind)
{
    const auto defaults = theme::first_category_defaults(oc);
    CHECK(oc.category_defaults == defaults);
    const auto& list = theme::theme_list(oc, kind);
    REQUIRE_FALSE(list.empty());
    return list.front().name;
}

[[nodiscard]] std::size_t file_count(const fs::path& dir)
{
    return fs::exists(dir) ? static_cast<std::size_t>(std::distance(fs::directory_iterator(dir), {}))
                           : 0;
}

/// Its one output is a plain Main, and Main its one stack.
void check_plain(Started& facade)
{
    CHECK(names(facade.outputs()) == std::vector<std::string>{"Main"});
    CHECK(facade.outputs().front().disabled_content_types.empty());
    CHECK(facade.open_library().settings().stacks.size() == 1);
    CHECK(file_count(facade.pictures_dir()) == 0);
}

}  // namespace

TEST_CASE("The first library starts with the shipped outputs, and a later one with a plain Main",
          "[app][library][outputs]")
{
    const TempDir tmp;
    std::vector<model::OutputConfig> first;
    {
        Started facade(tmp.path);
        first = facade.outputs();
        REQUIRE(names(first) == std::vector<std::string>{"Main", "Foldback", "Lower Thirds"});

        CHECK(default_theme(first[0], theme::ThemeKind::Song) == "SeventhSlide");
        CHECK(default_theme(first[1], theme::ThemeKind::Song) == "Current & Next");
        CHECK(default_theme(first[2], theme::ThemeKind::Song) == "Lower Third");
        CHECK(first[0].disabled_content_types.empty());
        CHECK(first[1].disabled_content_types.empty());
        auto off = first[2].disabled_content_types;
        std::sort(off.begin(), off.end());
        CHECK(off == std::vector<std::string>{"image", "live", "video", "web"});

        // Every theme has an id, and every picture is the theme's own copy.
        std::set<std::string> ids;
        std::size_t made = 0;
        for (const auto& oc : first) {
            CAPTURE(oc.name);
            CHECK_FALSE(oc.id.empty());
            ids.insert(oc.id);
            ++made;
            for (const auto kind : theme::k_theme_kinds) {
                (void)default_theme(oc, kind);
                for (const auto& entry : theme::theme_list(oc, kind)) {
                    ids.insert(entry.id);
                    ++made;
                }
            }
        }
        CHECK(ids.size() == made);
        CHECK_FALSE(ids.contains(""));
        CHECK(file_count(facade.pictures_dir()) == 2);
        for (const auto i : {0, 2}) {
            const auto& bg = first[i].bg_themes.front();
            const auto url = theme::theme_asset_url(bg, "bg");
            CAPTURE(url);
            REQUIRE(url.starts_with(theme::k_theme_bg_url_prefix));
            const auto file = url.substr(theme::k_theme_bg_url_prefix.size());
            CHECK(file.find(bg.id) != std::string::npos);
            CHECK(fs::file_size(facade.pictures_dir() / file)
                  == fs::file_size(source_outputs_dir()
                                   / (i == 0 ? "seventhslide.png" : "lower_third.png")));
        }

        const auto& settings = facade.open_library().settings();
        REQUIRE(settings.stacks.size() == 2);
        CHECK(settings.stacks[0].name == "Main");
        CHECK(settings.stacks[1].name == "Audio");
        CHECK(settings.stack_type_defaults.for_type("audio") == settings.stacks[1].id);
        CHECK(settings.stack_type_defaults.for_type("song") == settings.stacks[0].id);

        REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
        check_plain(facade);

        // One deleted from the first library stays deleted.
        REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        REQUIRE(facade.library_show()
                    .outputSettings()
                    ->deleteOutput(QStringLiteral("Foldback"))
                    .isEmpty());
    }
    Started again(tmp.path);
    REQUIRE(names(again.outputs()) == std::vector<std::string>{"Main", "Lower Thirds"});
    CHECK(again.outputs().front().id == first.front().id);
    CHECK(again.open_library().settings().stacks.size() == 2);
}

TEST_CASE("The first library starts with a plain Main when the shipped outputs cannot be read",
          "[app][library][outputs]")
{
    const TempDir shipped;
    fs::copy(source_outputs_dir(), shipped.path, fs::copy_options::recursive);
    SECTION("one is broken") { std::ofstream(shipped.path / "lower_thirds.json") << "{"; }
    SECTION("a picture is missing") { fs::remove(shipped.path / "lower_third.png"); }
    const TempDir tmp;
    Started facade(tmp.path, shipped.path);
    check_plain(facade);
}
