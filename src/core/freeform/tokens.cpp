#include "seventhslide/freeform/tokens.hpp"

#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/parse/section_labels.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <unordered_set>
#include <utility>

namespace seventhslide::freeform {
namespace {

bool is_name_char(char c) noexcept
{
    return util::is_lower(c) || util::is_digit(c) || c == '_' || c == '-';
}

/// The one brace walk. Calls ``fn(start, end, name, hide)`` for every well-formed
/// ``{name}`` / ``{-name}``; ``[start, end)`` spans the braces. Anything else -
/// an unbalanced brace, a nested one, a newline inside, an illegal name - is
/// skipped silently and stays literal text for every caller.
void for_each_token(std::string_view text, auto&& fn)
{
    for (auto span = util::next_brace_span(text, 0); span;
         span = util::next_brace_span(text, span->end)) {
        auto inner = span->inner(text);
        bool hide = false;
        if (!inner.empty() && inner.front() == '-') {
            hide = true;
            inner.remove_prefix(1);
        }
        if (is_valid_field_name(inner)) {
            fn(span->begin, span->end, inner, hide);
        }
    }
}

/// Every text string a token can live in: text objects on every deck's slides,
/// plus the cue list while line control owns the lines. ``fn`` gets the text
/// const when ``doc`` is.
void for_each_document_text(auto& doc, auto&& fn)
{
    for (auto& deck : doc.decks) {
        for (auto& slide : deck.slides) {
            for (auto& obj : slide.objects) {
                if (obj.type == ObjectType::Text) {
                    fn(obj.text);
                } else if (obj.type == ObjectType::Table) {
                    for (auto& cell : obj.table.cells) {
                        fn(cell);
                    }
                }
            }
        }
    }
    if (doc.line_control) {
        for (auto& cue : doc.cues) {
            fn(cue.text);
        }
    }
}

} // namespace

bool is_valid_field_name(std::string_view name) noexcept
{
    return !name.empty() && name.size() <= k_max_field_name && util::is_lower(name.front())
        && std::ranges::all_of(name, is_name_char);
}

std::string sanitize_field_name(std::string_view raw)
{
    const auto trimmed = util::trim_view(raw);
    std::string out;
    out.reserve(trimmed.size());
    for (const char ch : trimmed) {
        const char c = util::to_lower(ch);
        if (is_name_char(c)) {
            out.push_back(c);
        } else if (util::is_space(c)) {
            out.push_back('_');
        }
    }
    while (!out.empty() && !util::is_lower(out.front())) {
        out.erase(out.begin());
    }
    if (out.size() > k_max_field_name) {
        out.resize(k_max_field_name);
    }
    return out;
}

std::string field_token(std::string_view name, bool hide)
{
    std::string out = hide ? "{-" : "{";
    out.append(name);
    out.push_back('}');
    return out;
}

std::string fresh_field_name(const std::vector<std::string>& taken)
{
    for (int n = 1;; ++n) {
        std::string name = "field-" + std::to_string(n);
        if (std::ranges::find(taken, name) == taken.end()) {
            return name;
        }
    }
}

std::string substitute_fields(std::string_view text,
                              const std::map<std::string, std::string>& values)
{
    std::string result;
    bool first = true;
    for (const auto line : util::split(text, "\n")) {
        std::string filled;
        std::size_t pos = 0;
        // A ``{-token}`` whose value is set but blank takes its whole line away.
        bool drop = false;
        for_each_token(line, [&](std::size_t b, std::size_t e, std::string_view name, bool hide) {
            const auto it = values.find(std::string(name));
            if (it == values.end()) {
                return;  // No value declared for this name: the token stays.
            }
            const auto value = util::trim_view(it->second);
            drop = drop || (hide && value.empty());
            filled.append(line.substr(pos, b - pos)).append(value);
            pos = e;
        });
        if (drop) {
            continue;
        }
        if (!first) {
            result.push_back('\n');
        }
        first = false;
        result.append(filled).append(line.substr(pos));
    }
    return result;
}

bool is_section_token(const Document& doc, std::string_view name)
{
    return parse::is_section_token(name) && !doc.fields.contains(std::string(name));
}

bool is_live_token(const Document& doc, std::string_view name)
{
    return is_section_token(doc, name)
           || ((name == layout::k_message_token || name == layout::k_organization_token)
               && !doc.fields.contains(std::string(name)));
}

void set_organization_name(Document& doc, std::string_view name)
{
    // Not over a field of the document's own. A field is markup; the name is
    // plain text.
    doc.fields.try_emplace(std::string(layout::k_organization_token), model::escape_markup_text(name));
}

bool uses_section_tokens(const Document& doc, const Object& obj)
{
    const auto has_one = [&](std::string_view text) {
        bool found = false;
        for_each_token(text, [&](std::size_t, std::size_t, std::string_view name, bool) {
            found = found || is_section_token(doc, name);
        });
        return found;
    };
    if (obj.type == ObjectType::Table) {
        return std::ranges::any_of(obj.table.cells, has_one);
    }
    if (obj.type != ObjectType::Text) {
        return false;
    }
    if (obj.cue_linked && doc.line_control) {
        return std::ranges::any_of(doc.cues, has_one, &Cue::text)
               || std::ranges::any_of(obj.cue_overlays,
                                      [&](const auto& overlay) { return has_one(overlay.second); });
    }
    return has_one(obj.text);
}

std::vector<std::string> collect_field_names(const Document& doc)
{
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;
    for_each_document_text(doc, [&](std::string_view text) {
        for_each_token(text, [&](std::size_t, std::size_t, std::string_view name, bool) {
            if (!is_live_token(doc, name) && seen.emplace(name).second) {
                names.emplace_back(name);
            }
        });
    });
    return names;
}

int count_field_usage(const Document& doc, std::string_view name)
{
    int count = 0;
    for_each_document_text(doc, [&](std::string_view text) {
        for_each_token(text, [&](std::size_t, std::size_t, std::string_view hit, bool) {
            if (hit == name) {
                ++count;
            }
        });
    });
    return count;
}

void rewrite_field_token(Document& doc, std::string_view old_name, std::string_view new_name)
{
    // The cues as they were, so each linked box's styling of one can follow
    // its new text.
    const std::vector<Cue> before = doc.line_control ? doc.cues : std::vector<Cue>{};
    for_each_document_text(doc, [&](std::string& text) {
        std::string next;
        std::size_t pos = 0;
        for_each_token(text, [&](std::size_t b, std::size_t e, std::string_view hit, bool hide) {
            if (hit != old_name) {
                return;
            }
            next.append(text, pos, b - pos);
            if (!new_name.empty()) {
                next += field_token(new_name, hide);
            }
            pos = e;
        });
        if (pos > 0) {
            next.append(text, pos);
            text = std::move(next);
        }
    });
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].text != doc.cues[i].text) {
            carry_cue_overlays(doc, before[i], doc.cues[i]);
        }
    }
}

void prune_invalid_fields(Document& doc)
{
    std::erase_if(doc.fields, [](const auto& field) { return !is_valid_field_name(field.first); });
}

} // namespace seventhslide::freeform
