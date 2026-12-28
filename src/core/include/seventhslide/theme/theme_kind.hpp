#pragma once

// What each kind of theme is. An output keeps a list of each: Song themes,
// Bible themes and Media themes (each the text theme of its category) and
// background themes. Everything that asks what belongs to a kind - which
// design contexts, which settings, what a thumbnail shows - asks here.

#include "seventhslide/theme/theme_elements.hpp"
#include "seventhslide/theme/theme_picks.hpp"

#include <iterator>
#include <optional>
#include <span>
#include <string_view>

namespace seventhslide::theme {

enum class ThemeKind {
    Song,
    Bible,
    Media,
    Bg,
};

inline constexpr util::Named<ThemeKind> k_theme_kind_names[] = {
    {ThemeKind::Song, "song"},
    {ThemeKind::Bible, "bible"},
    {ThemeKind::Media, "media"},
    {ThemeKind::Bg, "bg"},
};
[[nodiscard]] constexpr const auto& enum_names(ThemeKind) noexcept { return k_theme_kind_names; }

inline constexpr ThemeKind k_theme_kinds[] = {
    ThemeKind::Song,
    ThemeKind::Bible,
    ThemeKind::Media,
    ThemeKind::Bg,
};
static_assert(std::size(k_theme_kind_names) == std::size(k_theme_kinds));

[[nodiscard]] std::optional<ThemeKind> parse_theme_kind(std::string_view raw) noexcept;

[[nodiscard]] constexpr ThemeKind text_kind_of(ThemeCategory category) noexcept
{
    switch (category) {
    case ThemeCategory::Song:
        return ThemeKind::Song;
    case ThemeCategory::Bible:
        return ThemeKind::Bible;
    case ThemeCategory::Media:
        return ThemeKind::Media;
    }
    return ThemeKind::Song;
}

[[nodiscard]] constexpr ThemeKind kind_of(const PickSlot& slot) noexcept
{
    return slot.field == ThemeField::Bg ? ThemeKind::Bg : text_kind_of(slot.category);
}

/// The design contexts a theme of ``kind`` holds, in the designer's order;
/// none for a background. Every context is one kind's.
[[nodiscard]] std::span<const ElementContext> contexts_of(ThemeKind kind) noexcept;

/// The kind whose themes hold ``ctx``.
[[nodiscard]] ThemeKind kind_of(ElementContext ctx) noexcept;

/// The context a theme of ``kind`` is shown in first: in its thumbnail, and
/// when the designer opens it. ``kind`` is a text kind.
[[nodiscard]] ElementContext primary_context(ThemeKind kind) noexcept;

/// Whether ``key`` is one of the settings a theme of ``kind`` stores.
[[nodiscard]] bool is_theme_key(ThemeKind kind, std::string_view key) noexcept;

}  // namespace seventhslide::theme
