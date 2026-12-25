#include "seventhslide/db/font_repository.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/output_config.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/util/strings.hpp"

#include <nlohmann/json.hpp>

#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <functional>
#include <utility>

namespace seventhslide::db {
namespace {

constexpr auto k_columns = "filename, display_name, family, style, bold, italic, variable, added_at";
constexpr auto k_order = " ORDER BY family COLLATE NOCASE, bold, italic, added_at DESC, filename";

[[nodiscard]] LibraryFont font_from(const QSqlQuery& q)
{
    LibraryFont f;
    f.filename = q.value(0).toString().toStdString();
    f.display_name = q.value(1).toString().toStdString();
    f.family = q.value(2).toString().toStdString();
    f.style = q.value(3).toString().toStdString();
    f.bold = q.value(4).toInt() != 0;
    f.italic = q.value(5).toInt() != 0;
    f.variable = q.value(6).toInt() != 0;
    f.added_at = q.value(7).toLongLong();
    return f;
}

/// The names in the ``<font=Name>`` tags of rich text, as a slide reads them.
void note_font_tags(std::string_view text, std::set<std::string>& out)
{
    for (auto at = text.find('<'); at != std::string_view::npos; at = text.find('<', at + 1)) {
        const auto tag = model::match_markup_tag(text.substr(at));
        if (tag && tag->name == "font" && !tag->value.empty()) {
            out.insert(tag->value);
        }
    }
}

/// The families in a document's JSON, however it is nested. Not recursive: a row
/// that came by sync could nest as deep as it likes.
void note_font_names(const nlohmann::json& document, std::set<std::string>& out)
{
    std::vector<const nlohmann::json*> open{&document};
    while (!open.empty()) {
        const auto* value = open.back();
        open.pop_back();
        if (value->is_string()) {
            note_font_tags(value->get_ref<const std::string&>(), out);
        } else if (value->is_array()) {
            for (const auto& item : *value) {
                open.push_back(&item);
            }
        } else if (value->is_object()) {
            for (const auto& [key, item] : value->items()) {
                if ((key == "font_family" || key == "verse_font_family") && item.is_string()) {
                    if (!item.get_ref<const std::string&>().empty()) {
                        out.insert(item.get<std::string>());
                    }
                    continue;
                }
                // A song body's two follow-lines line types name a family each.
                if ((key == "active_line" || key == "other_lines") && item.is_object()) {
                    if (auto family = json::str_or(item, "family"); !family.empty()) {
                        out.insert(std::move(family));
                    }
                }
                open.push_back(&item);
            }
        }
    }
}

/// What output ``document`` names: each of its themes apart
/// (``theme(theme, list)``), then what it names outside them
/// (``output(families)``).
template <typename Theme, typename Output>
void read_output_fonts(nlohmann::json document, const Theme& theme, const Output& output)
{
    for (const auto& list : model::k_output_theme_lists) {
        const auto key = std::string(list.key);
        const auto themes = document.find(key);
        if (themes == document.end() || !themes->is_array()) {
            continue;
        }
        for (const auto& each : *themes) {
            if (each.is_object()) {
                theme(each, list);
            }
        }
        document.erase(key);
    }
    output(font_families_named_in(document));
}

/// Each thing in the library that can name a family, with the families it
/// names: the outputs' themes, the outputs, profiles, songs, Freeform items,
/// service rows, then each signage program's, each in the order the library
/// lists it. What names none is passed over.
void for_each_naming(Database& db,
                     const std::function<void(const FontUse&, const std::set<std::string>&)>& take)
{
    const auto parsed = [](const QVariant& text) {
        return parse_json_text(text.toString(), nlohmann::json(nlohmann::json::value_t::discarded));
    };
    const auto give = [&take](const FontUse& use, const std::set<std::string>& families) {
        if (!families.empty()) {
            take(use, families);
        }
    };

    // Outputs' rows (their data first): an output's themes are in its data, so
    // each is told of apart, and the output for what it names outside them,
    // after every output's themes.
    const auto give_outputs = [&](QSqlQuery& rows, const auto& theme_use, const auto& output_use) {
        std::vector<std::pair<FontUse, std::set<std::string>>> outputs_named;
        while (rows.next()) {
            auto document = parsed(rows.value(0));
            if (!document.is_object()) {
                continue;
            }
            const auto output = json::str_or(document, "name");
            const auto id = json::str_or(document, "id");
            read_output_fonts(
                std::move(document),
                [&](const nlohmann::json& theme, const model::OutputThemeList& list) {
                    give(theme_use(theme, list, output), font_families_named_in(theme));
                },
                [&](std::set<std::string> families) {
                    outputs_named.emplace_back(output_use(output, id), std::move(families));
                });
        }
        for (const auto& [use, families] : outputs_named) {
            give(use, families);
        }
    };
    // Service items' rows, or a program's entries' (their data and type first).
    const auto give_items = [&](QSqlQuery& rows, const auto& use_of) {
        while (rows.next()) {
            model::ServiceItem item;
            item.data = parsed(rows.value(0));
            item.item_type = rows.value(1).toString().toStdString();
            if (!item.data.is_discarded()) {
                give(use_of(item), font_families_named_in(item.data));
            }
        }
    };

    auto outputs = exec(db,
                        QStringLiteral("SELECT data FROM outputs WHERE data LIKE '%font%' "
                                       "ORDER BY order_num, id"),
                        {}, "read which fonts the outputs name");
    give_outputs(
        outputs,
        [](const nlohmann::json& theme, const model::OutputThemeList& list, const std::string& output) {
            return FontUse{FontUse::Kind::Theme, json::str_or(theme, "name"), output,
                           json::str_or(theme, "id"), std::string(list.kind)};
        },
        [](const std::string& output, const std::string& id) {
            return FontUse{FontUse::Kind::Output, output, {}, id, {}};
        });

    auto profiles = exec(db,
                         QStringLiteral("SELECT data, name, id FROM style_profiles "
                                        "WHERE data LIKE '%font%' "
                                        "ORDER BY sort_order, name COLLATE NOCASE, id"),
                         {}, "read which fonts the profiles name");
    while (profiles.next()) {
        const auto document = parsed(profiles.value(0));
        if (!document.is_discarded()) {
            give(FontUse{FontUse::Kind::Profile, profiles.value(1).toString().toStdString(), {},
                         profiles.value(2).toString().toStdString(), {}},
                 font_families_named_in(document));
        }
    }

    auto songs = exec(db,
                      QStringLiteral("SELECT lyrics, title, id FROM songs WHERE lyrics LIKE '%<font=%' "
                                     "ORDER BY title COLLATE NOCASE, id"),
                      {}, "read which fonts the songs name");
    while (songs.next()) {
        std::set<std::string> families;
        note_font_tags(songs.value(0).toString().toStdString(), families);
        give(FontUse{FontUse::Kind::Song, songs.value(1).toString().toStdString(), {},
                     songs.value(2).toString().toStdString(), {}},
             families);
    }

    auto freeform = exec(db,
                         QStringLiteral("SELECT document, name, id FROM freeform_items "
                                        "WHERE document LIKE '%font%' "
                                        "ORDER BY name COLLATE NOCASE, id"),
                         {}, "read which fonts the Freeform items name");
    while (freeform.next()) {
        const auto document = parsed(freeform.value(0));
        if (!document.is_discarded()) {
            // A Freeform item's name can carry markup, as the rundown's titles do.
            const auto name = model::strip_markup_tags(freeform.value(1).toString().toStdString());
            give(FontUse{FontUse::Kind::Freeform, util::trim(name), {},
                         freeform.value(2).toString().toStdString(), {}},
                 font_families_named_in(document));
        }
    }

    auto items = exec(db,
                      QStringLiteral("SELECT i.data, i.item_type, s.name, i.id FROM service_items i "
                                     "LEFT JOIN services s ON s.id = i.service_id "
                                     "WHERE i.data LIKE '%font%' "
                                     "ORDER BY s.service_at DESC, s.id, i.order_num, i.id"),
                      {}, "read which fonts the services name");
    give_items(items, [&items](const model::ServiceItem& item) {
        return FontUse{FontUse::Kind::ServiceItem, item.title(), items.value(2).toString().toStdString(),
                       items.value(3).toString().toStdString(), item.item_type};
    });

    // A signage program's: its outputs' themes and outputs, then its entries,
    // program by program.
    auto program_outputs = prepare(db,
                                   QStringLiteral("SELECT data FROM signage_outputs "
                                                  "WHERE program_id = ? AND data LIKE '%font%' "
                                                  "ORDER BY order_num, id"),
                                   "read which fonts a program's outputs name");
    auto entries = prepare(db,
                           QStringLiteral("SELECT data, item_type FROM signage_entries "
                                          "WHERE program_id = ? AND data LIKE '%font%' "
                                          "ORDER BY order_num, uid"),
                           "read which fonts a program's entries name");
    auto programs = exec(db,
                         QStringLiteral("SELECT id, name FROM signage_programs "
                                        "ORDER BY sort_order, uid"),
                         {}, "list the programs");
    while (programs.next()) {
        const auto use = [name = programs.value(1).toString().toStdString(),
                          id = programs.value(0).toString().toStdString()](std::string what,
                                                                           std::string kind) {
            return FontUse{FontUse::Kind::Program, std::move(what), name, id, std::move(kind)};
        };
        exec(program_outputs, {programs.value(0)}, "read which fonts a program's outputs name");
        give_outputs(
            program_outputs,
            [&use](const nlohmann::json& theme, const model::OutputThemeList& /*list*/,
                   const std::string& /*output*/) { return use(json::str_or(theme, "name"), "theme"); },
            [&use](const std::string& output, const std::string& /*id*/) { return use(output, "output"); });
        exec(entries, {programs.value(0)}, "read which fonts a program's entries name");
        give_items(entries, [&use](const model::ServiceItem& item) { return use(item.title(), item.item_type); });
    }
}

}  // namespace

std::set<std::string> font_families_named_in(const nlohmann::json& document)
{
    std::set<std::string> out;
    note_font_names(document, out);
    return out;
}

void FontRepository::add(const LibraryFont& font)
{
    exec(db_,
         QStringLiteral("INSERT INTO font_files (%1) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                        "ON CONFLICT(filename) DO UPDATE SET display_name = excluded.display_name, "
                        "family = excluded.family, style = excluded.style, bold = excluded.bold, "
                        "italic = excluded.italic, variable = excluded.variable, "
                        "added_at = excluded.added_at")
             .arg(QLatin1String(k_columns)),
         {sql_text(font.filename), sql_text(font.display_name), sql_text(font.family),
          sql_text(font.style), font.bold ? 1 : 0, font.italic ? 1 : 0, font.variable ? 1 : 0,
          static_cast<qint64>(font.added_at)},
         "add a font");
}

bool FontRepository::remove(std::string_view filename)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM font_files WHERE filename = ?"),
                  {sql_text(filename)}, "remove a font");
    return q.numRowsAffected() > 0;
}

std::optional<LibraryFont> FontRepository::get(std::string_view filename)
{
    return first_row(exec(db_,
                          QStringLiteral("SELECT %1 FROM font_files WHERE filename = ?")
                              .arg(QLatin1String(k_columns)),
                          {sql_text(filename)}, "read a font"),
                     font_from);
}

std::vector<LibraryFont> FontRepository::list_all()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT %1 FROM font_files%2")
                      .arg(QLatin1String(k_columns), QLatin1String(k_order)),
                  {}, "list the fonts");
    return rows_of(q, font_from);
}

std::vector<LibraryFont> FontRepository::list_faces()
{
    auto out = list_all();
    const auto again = std::ranges::unique(out, [](const LibraryFont& a, const LibraryFont& b) {
        return util::iequals(a.family, b.family) && a.bold == b.bold && a.italic == b.italic;
    });
    out.erase(again.begin(), again.end());
    return out;
}

std::vector<LibraryFont> FontRepository::list_family(std::string_view family)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT %1 FROM font_files "
                                 "WHERE family = ? COLLATE NOCASE%2")
                      .arg(QLatin1String(k_columns), QLatin1String(k_order)),
                  {sql_text(family)}, "list a font family");
    return rows_of(q, font_from);
}

std::set<std::string> FontRepository::families_named()
{
    std::set<std::string> out;
    for_each_naming(db_, [&out](const FontUse& /*use*/, const std::set<std::string>& families) {
        out.insert(families.begin(), families.end());
    });
    return out;
}

std::vector<FontUse> FontRepository::uses_of(std::string_view family)
{
    std::vector<FontUse> out;
    for_each_naming(db_, [&](const FontUse& use, const std::set<std::string>& families) {
        if (std::ranges::any_of(families, [family](const auto& named) { return util::iequals(named, family); })) {
            out.push_back(use);
        }
    });
    return out;
}

bool FontRepository::bundled_taken()
{
    return library_flag(db_, k_bundled_fonts_key);
}

void FontRepository::note_bundled_taken()
{
    set_library_flag(db_, k_bundled_fonts_key);
}

}  // namespace seventhslide::db
