// The outputs that come with the app (packaging/default_outputs).

#include <seventhslide/model/output_config.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

using namespace seventhslide;

namespace {

[[nodiscard]] std::filesystem::path source_dir()
{
    return test::fixtures_dir("").parent_path().parent_path();
}

void check_font(const nlohmann::json& owner, const char* key)
{
    if (const auto font = owner.find(key); font != owner.end()) {
        CAPTURE(*font);
        CHECK(std::filesystem::is_directory(source_dir() / "third_party" / "fonts"
                                            / font->get<std::string>()));
    }
}

}  // namespace

TEST_CASE("A default output's themes hold only what the app reads, in fonts it ships", "[theme]")
{
    int outputs = 0;
    for (const auto& file :
         std::filesystem::directory_iterator(source_dir() / "packaging" / "default_outputs")) {
        if (file.path().extension() != ".json") {
            continue;
        }
        ++outputs;
        CAPTURE(file.path().filename().string());
        const auto stored = test::load_json(file.path());
        const auto oc = model::OutputConfig::from_dict(stored);

        for (const auto kind : theme::k_theme_kinds) {
            for (const auto& entry : theme::theme_list(oc, kind)) {
                CAPTURE(entry.name);
                CHECK(theme::filter_theme_style(kind, entry.style) == entry.style);
                if (const auto picture = theme::theme_asset_url(entry, "bg"); !picture.empty()) {
                    CHECK(std::filesystem::is_regular_file(file.path().parent_path() / picture));
                }

                const auto& elements = theme::element_model(entry.style);
                const auto read = theme::ElementSet::from_json(elements).to_json();
                for (const auto& [context, list] : elements.items()) {
                    if (!list.is_array()) {
                        continue;
                    }
                    CAPTURE(context);
                    REQUIRE(read.at(context).size() == list.size());
                    for (std::size_t i = 0; i < list.size(); ++i) {
                        check_font(list[i], "font_family");
                        check_font(list[i].value("body", nlohmann::json::object()),
                                   "verse_font_family");
                        for (const auto& [key, value] : list[i].items()) {
                            CAPTURE(key);
                            CHECK(read.at(context)[i].contains(key));
                        }
                        CHECK(read.at(context)[i].value("conditions", nlohmann::json())
                              == list[i].value("conditions", nlohmann::json()));
                    }
                }
            }
        }
    }
    CHECK(outputs == 3);
}
