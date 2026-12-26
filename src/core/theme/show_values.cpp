#include "seventhslide/theme/show_values.hpp"

#include "seventhslide/layout/overlays.hpp"

#include <algorithm>
#include <span>
#include <string_view>

namespace seventhslide::theme {
namespace {

struct ShowValue {
    std::string_view name;
    /// Where a picker offers it. None for a second name of another value, and
    /// for a yes or no, which is for conditions.
    std::span<const ElementContext> offered{};
};

constexpr ElementContext k_song[] = {ElementContext::Song, ElementContext::Titles};
constexpr ElementContext k_bible[] = {ElementContext::Bible};
constexpr ElementContext k_sections[] = {ElementContext::Song, ElementContext::Titles,
                                         ElementContext::Bible};
constexpr ElementContext k_slides[] = {ElementContext::Song, ElementContext::Titles,
                                       ElementContext::Bible, ElementContext::Image};
constexpr ElementContext k_media[] = {ElementContext::Image, ElementContext::Video,
                                      ElementContext::Web, ElementContext::Live};

/// In the order a picker lists them, ``parse::k_section_tokens`` among them.
constexpr ShowValue k_values[] = {
    {"song-title", k_song},
    {"songbooks", k_song},
    {"authors", k_song},
    {"words-by", k_song},
    {"music-by", k_song},
    {"key", k_song},
    {"written-key", k_song},
    {"capo", k_song},
    {"meter", k_song},
    {"topics", k_song},
    {"copyright", k_song},
    {"ccli-number", k_song},
    {"ccli-license", k_song},
    {"shows-copyright"},
    {"reference", k_bible},
    {"ref"},
    {"book", k_bible},
    {"chapter", k_bible},
    {"verses", k_bible},
    {"verse-start", k_bible},
    {"verse-end", k_bible},
    {"version", k_bible},
    {"media-title", k_media},
    {"current-verse", k_sections},
    {"current-verse-num", k_sections},
    {"current-verse-type", k_sections},
    {"current-verse-type-s", k_sections},
    {"current-verse-plays", k_song},
    {"next-verse", k_sections},
    {"next-verse-num", k_sections},
    {"next-verse-type", k_sections},
    {"next-verse-type-s", k_sections},
    {"slide-num", k_slides},
    {"slide-count", k_slides},
    {"last-slide"},
    {"output-name", k_element_contexts},
    {layout::k_organization_token, k_element_contexts},
};

}  // namespace

std::vector<std::string> token_names(ElementContext ctx, const std::vector<std::string>& songbooks)
{
    std::vector<std::string> out;
    for (const auto& value : k_values) {
        if (std::ranges::find(value.offered, ctx) == value.offered.end()) {
            continue;
        }
        out.emplace_back(value.name);
        if (value.name != "songbooks") {
            continue;
        }
        for (const auto& book : songbooks) {
            if (book.find_first_of("{}") != std::string::npos) {
                continue;
            }
            for (const auto token : layout::k_songbook_variables) {
                out.push_back(layout::songbook_token(token, book));
            }
        }
    }
    out.emplace_back(layout::k_message_token);
    return out;
}

std::map<std::string, std::string> value_pool(const std::map<std::string, std::string>& values)
{
    std::map<std::string, std::string> pool;
    for (const auto& value : k_values) {
        pool.emplace(value.name, "");
    }
    for (const auto& [name, value] : values) {
        pool.insert_or_assign(layout::token_key(name), value);
    }
    return pool;
}

}  // namespace seventhslide::theme
