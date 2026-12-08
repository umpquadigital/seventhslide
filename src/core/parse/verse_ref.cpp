#include <seventhslide/parse/verse_ref.hpp>

#include <seventhslide/util/strings.hpp>

#include <cstddef>

namespace seventhslide::parse {

std::string format_verse_ref(VerseRef ref)
{
    return std::to_string(ref.chapter) + ':' + std::to_string(ref.verse);
}

std::optional<VerseRef> parse_verse_ref(std::string_view text)
{
    // Up to three digits, each side: nothing in range is longer.
    const auto read_number = [&](std::size_t& i) -> std::optional<int> {
        const std::size_t start = i;
        int value = 0;
        while (i < text.size() && i - start < 3 && util::is_digit(text[i])) {
            value = value * 10 + (text[i] - '0');
            ++i;
        }
        if (i == start || (i < text.size() && util::is_digit(text[i]))) {
            return std::nullopt;
        }
        return value;
    };
    std::size_t i = 0;
    const auto chapter = read_number(i);
    if (!chapter || i >= text.size() || text[i] != ':') {
        return std::nullopt;
    }
    ++i;
    const auto verse = read_number(i);
    if (!verse || i != text.size()) {
        return std::nullopt;
    }
    if (*chapter < 1 || *chapter > k_max_bible_chapter || *verse < 1
        || *verse > k_max_bible_verse) {
        return std::nullopt;
    }
    return VerseRef{.chapter = *chapter, .verse = *verse};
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
