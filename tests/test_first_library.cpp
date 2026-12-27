// The outputs and stacks an install's first library starts with.

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "fixture_files.hpp"
#include "scene_test_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/theme/theme_library.hpp>

#include <QString>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

using seventhslide::app::SessionFacade;
using seventhslide::test::files_in;
using seventhslide::test::TempDir;
using seventhslide::test::output_id;
using seventhslide::test::output_names;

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
struct Started : SessionFacade {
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

/// Its one output is a plain Main, and Main its one stack.
void check_plain(Started& facade)
{
    CHECK(output_names(facade.outputs()) == std::vector<std::string>{"Main"});
    CHECK(facade.outputs().front().disabled_content_types.empty());
    CHECK(facade.open_library().settings().stacks.size() == 1);
    CHECK(files_in(facade.pictures_dir()).empty());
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
        REQUIRE(output_names(first) == std::vector<std::string>{"Main", "Foldback", "Lower Thirds"});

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
            CHECK(oc.category_defaults == theme::first_category_defaults(oc));
            ids.insert(oc.id);
            ++made;
            for (const auto kind : theme::k_theme_kinds) {
                const auto& themes = theme::theme_list(oc, kind);
                REQUIRE_FALSE(themes.empty());
                for (const auto& entry : themes) {
                    ids.insert(entry.id);
                    ++made;
                }
            }
        }
        CHECK(ids.size() == made);
        CHECK_FALSE(ids.contains(""));
        CHECK(first[0].song_themes.front().name == "SeventhSlide");
        CHECK(first[1].song_themes.front().name == "Current & Next");
        CHECK(first[2].song_themes.front().name == "Lower Third");
        CHECK(files_in(facade.pictures_dir()).size() == 2);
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
                    ->deleteOutput(output_id(facade, QStringLiteral("Foldback")))
                    .isEmpty());
    }
    Started again(tmp.path);
    REQUIRE(output_names(again.outputs()) == std::vector<std::string>{"Main", "Lower Thirds"});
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
