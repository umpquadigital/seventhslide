#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/layout/song_key.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::layout {

model::RichLine styled_line(const model::RichLine& parsed, bool bold, bool italic, bool underline)
{
    const bool styled = std::any_of(parsed.begin(), parsed.end(), [](const model::TextSpan& sp) {
        return sp.style.has_inline_style();
    });
    if (!styled) {
        model::TextSpan run;
        run.text = model::plain_text(parsed);
        if (!parsed.empty()) {
            run.style.line = parsed.front().style.line;
        }
        run.style.bold = bold;
        run.style.italic = italic;
        run.style.underline = underline;
        return {std::move(run)};
    }
    model::RichLine out;
    out.reserve(parsed.size());
    for (const auto& sp : parsed) {
        if (!sp.text.empty()) {
            out.push_back(sp);
        }
    }
    if (out.empty()) {
        out.push_back({});
    }
    return out;
}

namespace {

[[nodiscard]] bool value_nonempty(std::string_view v) noexcept
{
    return !util::trim_view(v).empty();
}

/// The quotes a songbook's name may be written in, straight or curly.
constexpr std::array<std::string_view, 5> k_quotes{"\"", "\u201C", "\u201D", "\u2018", "\u2019"};

/// ``text`` without one quote at its start and one at its end.
[[nodiscard]] std::string_view unquoted(std::string_view text) noexcept
{
    for (const auto q : k_quotes) {
        if (text.starts_with(q)) {
            text.remove_prefix(q.size());
            break;
        }
    }
    for (const auto q : k_quotes) {
        if (text.ends_with(q)) {
            text.remove_suffix(q.size());
            break;
        }
    }
    return util::trim_view(text);
}

/// Whether ``key`` is a songbook's token (``tune:hymnal``).
[[nodiscard]] bool is_songbook_key(std::string_view key) noexcept
{
    const auto colon = key.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const auto name = key.substr(0, colon);
    return std::ranges::find(k_songbook_variables, name) != std::end(k_songbook_variables);
}

/// ``key``'s value in ``values``: none for a token not known, empty for a
/// songbook's token of a book the song is not in.
[[nodiscard]] std::optional<std::string_view> token_value(
    const std::map<std::string, std::string>& values, const std::string& key)
{
    if (const auto it = values.find(key); it != values.end()) {
        return std::string_view(it->second);
    }
    if (is_songbook_key(key)) {
        return std::string_view();
    }
    return std::nullopt;
}

/// One ``{name}`` or ``{-name}`` (required: its line drops when the value is
/// empty) in a line of template text.
struct Token {
    std::size_t begin = 0;  ///< the '{'
    std::size_t end = 0;    ///< one past the '}'
    std::string key;
    bool required = false;
};

/// The first token at or after ``from`` (see ``util::next_brace_span``).
[[nodiscard]] std::optional<Token> next_token(std::string_view line, std::size_t from)
{
    const auto span = util::next_brace_span(line, from);
    if (!span) {
        return std::nullopt;
    }
    Token t;
    t.begin = span->begin;
    t.end = span->end;
    auto inner = util::trim_view(span->inner(line));
    if (!inner.empty() && inner.front() == '-') {
        t.required = true;
        inner.remove_prefix(1);
    }
    t.key = token_key(inner);
    return t;
}

[[nodiscard]] bool line_has_required_empty_token(
    std::string_view line,
    const std::map<std::string, std::string>& values)
{
    for (auto t = next_token(line, 0); t; t = next_token(line, t->end)) {
        if (!t->required) {
            continue;
        }
        const auto value = token_value(values, t->key);
        if (value && !value_nonempty(*value)) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::string token_key(std::string_view name)
{
    const auto colon = name.find(':');
    if (colon == std::string_view::npos) {
        return util::to_lower(util::trim_view(name));
    }
    return util::to_lower(util::trim_view(name.substr(0, colon))) + ':'
           + util::to_lower(unquoted(util::trim_view(name.substr(colon + 1))));
}

std::string songbook_token(std::string_view token, std::string_view book)
{
    std::string out(token);
    out += ':';
    out += book;
    return out;
}

std::vector<std::string> template_token_names(const std::vector<std::string>& songbooks)
{
    std::vector<std::string> out;
    for (const auto name : k_template_variables) {
        out.emplace_back(name);
        if (name != "songbooks") {
            continue;
        }
        for (const auto& book : songbooks) {
            if (book.find_first_of("{}") != std::string::npos) {
                continue;
            }
            for (const auto token : k_songbook_variables) {
                out.push_back(songbook_token(token, book));
            }
        }
    }
    out.emplace_back(k_message_token);
    return out;
}

double clamp_overlay_line_height(double raw) noexcept
{
    if (!std::isfinite(raw)) {
        return canvas::k_default_line_height;
    }
    return std::round(std::clamp(raw, k_min_line_height, k_max_line_height) * 1000.0) / 1000.0;
}

int clamp_overlay_line_gap(int raw) noexcept
{
    return std::clamp(raw, 0, k_max_line_gap);
}

double clamp_overlay_letter_spacing(double raw) noexcept
{
    return std::round(clamp_letter_spacing_px(raw) * 1000.0) / 1000.0;
}

std::string substitute_variables(
    std::string_view text,
    const std::map<std::string, std::string>& values)
{
    std::string result;
    for (const auto line : util::split(text, "\n")) {
        if (line_has_required_empty_token(line, values)) {
            continue;
        }

        // Substitute known tokens (including empty -> ""); leave unknown braces.
        std::string out_line;
        std::size_t pos = 0;
        for (auto t = next_token(line, 0); t; t = next_token(line, pos)) {
            out_line.append(line.substr(pos, t->begin - pos));
            if (const auto value = token_value(values, t->key)) {
                out_line += util::trim_view(*value);
            } else {
                out_line.append(line.substr(t->begin, t->end - t->begin));
            }
            pos = t->end;
        }
        out_line.append(line.substr(pos));

        if (!result.empty()) {
            result.push_back('\n');
        }
        result += out_line;
    }
    return result;
}

std::map<std::string, std::string> song_token_values(
    const std::map<std::string, std::string>& song_vars)
{
    std::map<std::string, std::string> ctx;
    for (const auto name : k_template_variables) {
        ctx[token_key(name)] = "";
    }
    for (const auto& [name, val] : song_vars) {
        ctx[token_key(name)] = val;
    }
    return ctx;
}

std::map<std::string, std::string> song_template_vars(const model::Song& song,
                                                     std::string_view ccli_licence)
{
    std::map<std::string, std::string> vars;
    vars["song-title"] = song.title;
    std::string books;
    for (const auto& book : song.songbooks) {
        const auto label = model::songbook_label(book);
        if (label.empty()) {
            continue;
        }
        if (!books.empty()) {
            books += ", ";
        }
        books += label;
        if (!book.name.empty()) {
            vars.try_emplace(token_key(songbook_token("songbook-number", book.name)), book.entry);
            vars.try_emplace(token_key(songbook_token("tune", book.name)), book.tune);
        }
    }
    vars["songbooks"] = books;
    vars["authors"] = model::join_author_names(song.authors);
    vars["key"] = playing_key_text(song);
    vars["written-key"] = song.key;
    vars["capo"] = song.capo > 0 ? std::to_string(song.capo) : std::string();
    vars["meter"] = song.meter;
    vars["copyright"] = song.copyright;
    vars["ccli-number"] = song.ccli_song_number;
    vars["ccli-license"] = std::string(ccli_licence);
    return vars;
}

namespace {

/// ``span`` with its tokens filled in, onto ``out``; text left empty adds
/// nothing. A key is a run of its own that keeps its case: in a title shown
/// in capitals, Bb is not BB.
void append_filled(model::RichLine& out,
                   const model::TextSpan& span,
                   const std::map<std::string, std::string>& values)
{
    const auto push = [&](std::string text, bool keep_case) {
        if (text.empty()) {
            return;
        }
        model::TextSpan run = span;
        run.text = std::move(text);
        run.style.keep_case = keep_case;
        out.push_back(std::move(run));
    };
    const std::string_view text = span.text;
    std::size_t done = 0;
    for (auto t = next_token(text, 0); t; t = next_token(text, t->end)) {
        if (t->key != "key" && t->key != "written-key") {
            continue;
        }
        const auto value = token_value(values, t->key);
        if (!value) {
            continue;
        }
        push(substitute_variables(text.substr(done, t->begin - done), values), false);
        push(std::string(util::trim_view(*value)), true);
        done = t->end;
    }
    push(substitute_variables(text.substr(done), values), false);
}

}  // namespace

OverlayScene build_overlay_scene(
    const std::vector<OverlayBox>& templates,
    const std::map<std::string, std::string>& token_values)
{
    OverlayScene scene;
    for (const auto& tpl : templates) {
        OverlayBox ob = tpl;
        ob.lines.clear();
        canvas::fill_type_defaults(ob);
        ob.line_height = clamp_overlay_line_height(tpl.line_height);
        ob.line_gap = clamp_overlay_line_gap(tpl.line_gap);
        ob.letter_spacing = clamp_overlay_letter_spacing(tpl.letter_spacing);

        for (const auto& ln : tpl.lines) {
            if (line_has_required_empty_token(model::plain_text(ln), token_values)) {
                continue;
            }
            model::RichLine out;
            out.reserve(ln.size());
            for (const auto& sp : ln) {
                model::TextSpan run = sp;
                if (run.style.size_pct <= 0) {
                    run.style.size_pct = 100;
                }
                append_filled(out, run, token_values);
            }
            if (!value_nonempty(model::plain_text(out))) {
                continue;
            }
            ob.lines.push_back(std::move(out));
        }
        if (!ob.lines.empty()) {
            scene.boxes.push_back(std::move(ob));
        }
    }
    return scene;
}

bool holds_message(std::string_view text)
{
    for (auto t = next_token(text, 0); t; t = next_token(text, t->end)) {
        if (t->key == k_message_token) {
            return true;
        }
    }
    return false;
}

bool holds_message(const OverlayBox& box)
{
    return std::ranges::any_of(box.lines, [](const model::RichLine& line) {
        return std::ranges::any_of(
            line, [](const model::TextSpan& span) { return holds_message(span.text); });
    });
}

void fill_message(OverlayBox& box, std::string_view message)
{
    std::vector<model::RichLine> lines;
    std::vector<int> gaps;
    for (std::size_t i = 0; i < box.lines.size(); ++i) {
        auto line = std::move(box.lines[i]);
        bool filled = false;
        bool hidden = false;
        for (auto& span : line) {
            std::string text;
            std::size_t done = 0;
            for (auto t = next_token(span.text, 0); t; t = next_token(span.text, t->end)) {
                if (t->key != k_message_token) {
                    continue;
                }
                filled = true;
                hidden = hidden || (t->required && message.empty());
                text.append(span.text, done, t->begin - done).append(message);
                done = t->end;
            }
            if (done > 0) {
                span.text = text.append(span.text, done);
            }
        }
        if (hidden || (filled && !value_nonempty(model::plain_text(line)))) {
            continue;
        }
        lines.push_back(std::move(line));
        if (i < box.gaps_above.size()) {
            gaps.push_back(box.gaps_above[i]);
        }
    }
    box.lines = std::move(lines);
    box.gaps_above = std::move(gaps);
}

bool has_words(const OverlayBox& box)
{
    return std::ranges::any_of(box.lines, [](const model::RichLine& line) {
        return value_nonempty(model::plain_text(line));
    });
}

bool has_title_text(const OverlayScene& overlay)
{
    return std::ranges::any_of(overlay.boxes, [](const OverlayBox& box) {
        if (!holds_message(box)) {
            return true;
        }
        auto without = box;
        fill_message(without, {});
        return has_words(without);
    });
}

OverlayScene build_title_overlay_scene(
    const std::vector<OverlayBox>& templates,
    const std::map<std::string, std::string>& song_vars)
{
    return build_overlay_scene(templates, song_token_values(song_vars));
}

}  // namespace seventhslide::layout
