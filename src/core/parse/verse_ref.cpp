#include <seventhslide/parse/verse_ref.hpp>

#include <seventhslide/util/numbers.hpp>

namespace seventhslide::parse {

std::string format_verse_ref(VerseRef ref)
{
    return std::to_string(ref.chapter) + ':' + std::to_string(ref.verse);
}

std::optional<VerseRef> parse_verse_ref(std::string_view text)
{
    const auto colon = text.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    // Up to three digits, each side: nothing in range is longer. Zero, which
    // is out of range, for anything else.
    const auto number = [](std::string_view side) {
        return side.size() <= 3 ? util::number_of<int>(side).value_or(0) : 0;
    };
    const VerseRef ref{.chapter = number(text.substr(0, colon)),
                       .verse = number(text.substr(colon + 1))};
    if (ref.chapter < 1 || ref.chapter > k_max_bible_chapter || ref.verse < 1
        || ref.verse > k_max_bible_verse) {
        return std::nullopt;
    }
    return ref;
}

std::optional<LeadingVerseRef> split_leading_verse_ref(std::string_view text)
{
    const auto space = text.find(' ');
    const auto ref = parse_verse_ref(text.substr(0, space));
    if (!ref) {
        return std::nullopt;
    }
    return LeadingVerseRef{.ref = *ref,
                           .rest = space == std::string_view::npos ? std::string_view{}
                                                                   : text.substr(space + 1)};
}

}  // namespace seventhslide::parse
