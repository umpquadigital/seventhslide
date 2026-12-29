#pragma once

// The values a text theme can show as ``{token}``s, by name. What each reads
// comes from the item playing and the slide shown, or from the library's
// settings.

#include "seventhslide/theme/conditions.hpp"
#include "seventhslide/theme/theme_elements.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::theme {

/// The tokens a text box designed in ``ctx`` can use, in the order a picker
/// lists them. Each of ``songbooks`` (book names, as the library has them)
/// gives its ``layout::k_songbook_variables`` after ``songbooks``. A book whose
/// name holds a brace cannot be named in a token: it is left out. The stage
/// message's (``layout::k_message_token``) is last, in every theme.
[[nodiscard]] std::vector<std::string> token_names(ElementContext ctx,
                                                   const std::vector<std::string>& songbooks);

/// Every value by its ``layout::token_key``: those in ``values``, and the rest
/// empty, so a token the item has nothing for shows nothing and only an
/// unknown one stays as written.
[[nodiscard]] std::map<std::string, std::string> value_pool(
    const std::map<std::string, std::string>& values);

/// What a value reads as, and so how a condition can test it.
enum class ValueKind {
    Text,
    Number,
    VerseName,  ///< ``Verse 1``
    VerseType,  ///< ``Verse``: one of ``parse::k_verse_types``
    YesNo,      ///< empty for no
};

/// ``Text`` for a name not known.
[[nodiscard]] ValueKind value_kind(std::string_view name);

/// The values a condition can test on an element designed in ``ctx``, in the
/// order a picker lists them. Fewer than the tokens: not those that read the
/// same on every slide of an output, nor a second way to write another. With
/// each of ``songbooks``, as ``token_names`` has them.
[[nodiscard]] std::vector<std::string> condition_values(ElementContext ctx,
                                                        const std::vector<std::string>& songbooks);

/// The comparisons that mean something for ``kind``, in a picker's order.
[[nodiscard]] std::vector<Comparison> comparisons_for(ValueKind kind);

/// Whether ``comparison`` reads what the value is compared with.
[[nodiscard]] constexpr bool compares_with_text(Comparison comparison) noexcept
{
    return comparison != Comparison::Empty && comparison != Comparison::NotEmpty;
}

/// The span a number is picked from to compare with. A theme may have any text.
inline constexpr canvas::Range k_compared_range{0, 999999};

/// What a value of ``kind`` is compared with until another is given.
[[nodiscard]] std::string_view first_compared_with(ValueKind kind) noexcept;

/// The condition on ``name`` as it is added.
[[nodiscard]] Condition new_condition(std::string name);

}  // namespace seventhslide::theme
