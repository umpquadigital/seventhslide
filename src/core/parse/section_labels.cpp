#include "seventhslide/parse/section_labels.hpp"

#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/parse/verse_ref.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstddef>

namespace seventhslide::parse {
namespace {

constexpr util::Named<SectionLabel> k_labels[] = {
    {SectionLabel::Code, "code"},     {SectionLabel::Name, "name"},
    {SectionLabel::Type, "type"},     {SectionLabel::Letter, "letter"},
    {SectionLabel::Number, "number"},
};

[[nodiscard]] std::string_view code_at(std::span<const std::string> codes, int index)
{
    return index >= 0 && static_cast<std::size_t>(index) < codes.size()
               ? std::string_view{codes[static_cast<std::size_t>(index)]}
               : std::string_view{};
}

}  // namespace

std::string_view to_string(SectionLabel label) noexcept
{
    return util::name_of(k_labels, label);
}

SectionLabel section_label_from_string(std::string_view s) noexcept
{
    return util::value_of(k_labels, s);
}

std::string section_label(std::string_view code, SectionLabel label)
{
    const auto ref = parse_verse_ref(code);
    if (label == SectionLabel::Code) {
        return ref ? std::string(code) : util::to_upper(base_verse_code(code));
    }
    std::string type;
    std::string number;
    if (ref) {
        type = "Verse";
        number = std::to_string(ref->verse);
    } else {
        const auto verse = verse_label_from_code(code);
        if (verse.type.empty()) {
            return {};
        }
        type = verse.type;
        // A song has one title, so its number is left out. The rest take the
        // digits of the code: ``verse.number`` is clamped to 1-99.
        if (!is_title_code(util::to_lower(code))) {
            const auto base = base_verse_code(code);
            const auto digits = base.find_first_of("0123456789");
            number = digits != std::string::npos ? base.substr(digits)
                                                 : std::to_string(verse.number);
        }
    }
    switch (label) {
    case SectionLabel::Type:
        return type;
    case SectionLabel::Letter:
        return type.substr(0, 1);
    case SectionLabel::Number:
        return number;
    case SectionLabel::Code:
    case SectionLabel::Name:
        break;
    }
    return number.empty() ? type : type + ' ' + number;
}

int next_labelled_section(std::span<const std::string> codes, int after)
{
    for (auto i = static_cast<std::size_t>(std::max(-1, after) + 1); i < codes.size(); ++i) {
        if (!codes[i].empty()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool is_section_token(std::string_view name) noexcept
{
    return std::ranges::any_of(k_section_tokens,
                               [&](const SectionToken& token) { return token.name == name; });
}

std::map<std::string, std::string> section_token_values(std::string_view current,
                                                        std::string_view next)
{
    std::map<std::string, std::string> values;
    for (const auto& token : k_section_tokens) {
        const auto code = token.next ? next : current;
        values[std::string(token.name)] =
            code.empty() ? std::string() : section_label(code, token.label);
    }
    return values;
}

std::map<std::string, std::string> section_token_values(std::span<const std::string> codes,
                                                        int current, int next)
{
    return section_token_values(code_at(codes, current), code_at(codes, next));
}

}  // namespace seventhslide::parse
