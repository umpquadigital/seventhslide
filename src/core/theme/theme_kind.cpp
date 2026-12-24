#include "seventhslide/theme/theme_kind.hpp"

#include "seventhslide/model/theme_keys.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <iterator>

namespace seventhslide::theme {
namespace {

constexpr ElementContext k_song_contexts[] = {ElementContext::Song, ElementContext::Titles};
constexpr ElementContext k_bible_contexts[] = {ElementContext::Bible};
constexpr ElementContext k_media_contexts[] = {
    ElementContext::Image,
    ElementContext::Video,
    ElementContext::Web,
    ElementContext::Live,
};

constexpr util::Named<ThemeKind> k_kind_names[] = {
    {ThemeKind::Song, "song"},
    {ThemeKind::Bible, "bible"},
    {ThemeKind::Media, "media"},
    {ThemeKind::Bg, "bg"},
};
static_assert(std::size(k_kind_names) == std::size(k_theme_kinds));

}  // namespace

std::string_view to_string(ThemeKind kind) noexcept
{
    return util::name_of(k_kind_names, kind);
}

std::optional<ThemeKind> parse_theme_kind(std::string_view raw) noexcept
{
    return util::find_value(k_kind_names, raw);
}

std::span<const ElementContext> contexts_of(ThemeKind kind) noexcept
{
    switch (kind) {
    case ThemeKind::Song:
        return k_song_contexts;
    case ThemeKind::Bible:
        return k_bible_contexts;
    case ThemeKind::Media:
        return k_media_contexts;
    case ThemeKind::Bg:
        break;
    }
    return {};
}

ThemeKind kind_of(ElementContext ctx) noexcept
{
    switch (ctx) {
    case ElementContext::Song:
    case ElementContext::Titles:
        return ThemeKind::Song;
    case ElementContext::Bible:
        return ThemeKind::Bible;
    case ElementContext::Image:
    case ElementContext::Video:
    case ElementContext::Web:
    case ElementContext::Live:
        return ThemeKind::Media;
    }
    return ThemeKind::Song;
}

ElementContext primary_context(ThemeKind kind) noexcept
{
    const auto contexts = contexts_of(kind);
    return contexts.empty() ? ElementContext::Song : contexts.front();
}

bool is_theme_key(ThemeKind kind, std::string_view key) noexcept
{
    switch (kind) {
    case ThemeKind::Song:
        return model::key_in(key, model::k_song_theme_keys);
    case ThemeKind::Bible:
        return model::key_in(key, model::k_bible_theme_keys);
    case ThemeKind::Media:
        return model::key_in(key, model::k_media_theme_keys);
    case ThemeKind::Bg:
        return model::key_in(key, model::k_bg_theme_keys);
    }
    return false;
}

}  // namespace seventhslide::theme
