#include "seventhslide/theme/show_values.hpp"

#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <string_view>
#include <utility>

namespace seventhslide::theme {
namespace {

constexpr std::string_view k_songbooks = "songbooks";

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
    {k_songbooks, k_song},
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

struct TestedValue {
    std::string_view name;
    ValueKind kind;
    std::span<const ElementContext> offered;
};

/// In the order the condition picker lists them.
constexpr TestedValue k_tested[] = {
    {"current-verse", ValueKind::VerseName, k_sections},
    {"current-verse-num", ValueKind::Number, k_sections},
    // A passage's are all verses.
    {"current-verse-type", ValueKind::VerseType, k_song},
    {"current-verse-plays", ValueKind::Number, k_song},
    {"next-verse", ValueKind::VerseName, k_sections},
    {"next-verse-num", ValueKind::Number, k_sections},
    {"next-verse-type", ValueKind::VerseType, k_song},
    {"slide-num", ValueKind::Number, k_slides},
    {"slide-count", ValueKind::Number, k_slides},
    {"last-slide", ValueKind::YesNo, k_slides},
    {"song-title", ValueKind::Text, k_song},
    {"authors", ValueKind::Text, k_song},
    {"words-by", ValueKind::Text, k_song},
    {"music-by", ValueKind::Text, k_song},
    {"key", ValueKind::Text, k_song},
    {"capo", ValueKind::Number, k_song},
    {"meter", ValueKind::Text, k_song},
    {"topics", ValueKind::Text, k_song},
    {"copyright", ValueKind::Text, k_song},
    {"shows-copyright", ValueKind::YesNo, k_song},
    {"ccli-number", ValueKind::Text, k_song},
    {k_songbooks, ValueKind::Text, k_song},
    {"reference", ValueKind::Text, k_bible},
    {"book", ValueKind::Text, k_bible},
    {"chapter", ValueKind::Number, k_bible},
    {"verse-start", ValueKind::Number, k_bible},
    {"verse-end", ValueKind::Number, k_bible},
    {"version", ValueKind::Text, k_bible},
    {"media-title", ValueKind::Text, k_media},
};

[[nodiscard]] bool offers(std::span<const ElementContext> offered, ElementContext ctx)
{
    return std::ranges::find(offered, ctx) != offered.end();
}

/// The tokens of each of ``songbooks`` onto ``out``.
void add_songbook_tokens(std::vector<std::string>& out, const std::vector<std::string>& songbooks)
{
    for (const auto& book : songbooks) {
        if (book.find_first_of("{}") != std::string::npos) {
            continue;
        }
        for (const auto token : layout::k_songbook_variables) {
            out.push_back(layout::songbook_token(token, book));
        }
    }
}

}  // namespace

std::vector<std::string> token_names(ElementContext ctx, const std::vector<std::string>& songbooks)
{
    std::vector<std::string> out;
    for (const auto& value : k_values) {
        if (!offers(value.offered, ctx)) {
            continue;
        }
        out.emplace_back(value.name);
        if (value.name == k_songbooks) {
            add_songbook_tokens(out, songbooks);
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

ValueKind value_kind(std::string_view name)
{
    const auto key = layout::token_key(name);
    const auto found = std::ranges::find(k_tested, std::string_view(key), &TestedValue::name);
    return found != std::end(k_tested) ? found->kind : ValueKind::Text;
}

std::vector<std::string> condition_values(ElementContext ctx, const std::vector<std::string>& songbooks)
{
    std::vector<std::string> out;
    for (const auto& value : k_tested) {
        if (!offers(value.offered, ctx)) {
            continue;
        }
        out.emplace_back(value.name);
        if (value.name == k_songbooks) {
            add_songbook_tokens(out, songbooks);
        }
    }
    return out;
}

std::vector<Comparison> comparisons_for(ValueKind kind)
{
    using enum Comparison;
    switch (kind) {
    case ValueKind::Number:
        return {Is, IsNot, More, Less, NotEmpty, Empty};
    case ValueKind::VerseType:
        return {Is, IsNot, NotEmpty, Empty};
    case ValueKind::YesNo:
        return {NotEmpty, Empty};
    case ValueKind::Text:
    case ValueKind::VerseName:
        break;
    }
    return {Is, IsNot, Contains, NotEmpty, Empty};
}

std::string_view first_compared_with(ValueKind kind) noexcept
{
    switch (kind) {
    case ValueKind::Number:
        return "1";
    case ValueKind::VerseName:
        return "Verse 1";
    case ValueKind::VerseType:
        return parse::k_verse_types.front().name;
    case ValueKind::Text:
    case ValueKind::YesNo:
        break;
    }
    return {};
}

Condition new_condition(std::string name)
{
    const auto to = first_compared_with(value_kind(name));
    return {.value = std::move(name),
            .comparison = to.empty() ? Comparison::NotEmpty : Comparison::Is,
            .to = std::string(to)};
}

}  // namespace seventhslide::theme
