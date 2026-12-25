#pragma once

// Changes at random, of every kind a change file may hold: for the tests of
// writing and reading them. All are made from the schema and
// ``db/sync_tables.hpp``, so a table, field or reference added later is in
// them.

#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_columns.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/replicated_state.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

class ChangeSamples {
public:
    explicit ChangeSamples(std::uint64_t seed) : random_(seed) {}

    /// How many uids there are to draw from, so that records meet; 0 for no
    /// end of them.
    std::size_t uids = 0;
    /// Tables that a third of the records are of; empty for none.
    std::vector<std::string> often;
    /// The computers there are.
    std::vector<std::string> machines{"laptop", "chapel", "youth", "lobby"};

    /// A number below ``end``.
    std::size_t below(std::size_t end) { return static_cast<std::size_t>(random_() % end); }
    bool one_in(std::size_t n) { return below(n) == 0; }

    template <typename Range>
    const auto& one_of(const Range& range)
    {
        return range[below(std::size(range))];
    }

    std::string uid()
    {
        if (uids > 0) {
            return std::string(32, "0123456789abcdef"[below(uids)]);
        }
        std::string out;
        while (out.size() < 32) {
            out += "0123456789abcdef"[below(16)];
        }
        return out;
    }

    /// Text as a person or a program may leave it.
    std::string text()
    {
        static const std::vector<std::string> texts{
            "",
            "Holy, holy, holy",
            "[V1]\nLine one\r\nLine two\t\"quoted\" \\ slash",
            "\xC3\x89glise \xF0\x9F\x8E\xB5 \xE8\xAE\x9A\xE7\xBE\x8E",
            "a mark \xEF\xBB\xBF within",
            std::string("a zero \0 within", 15),
            "{\"half\": ",
            "null",
            "\x01\x7f",
            std::string(5000, 'x'),
        };
        return one_in(4) ? "Text " + std::to_string(below(1000)) : one_of(texts);
    }

    /// A word of a list, or a key that is text.
    std::string word()
    {
        static const std::vector<std::string> words{"Hope", "Joy", "Gr\xC3\xA2" "ce", "main", "HDMI-1", "a b"};
        return one_in(2) ? "word " + std::to_string(below(50)) : one_of(words);
    }

    /// A key of ``table``'s form.
    std::string key(std::string_view table)
    {
        const auto& t = *db::sync_table(table);
        if (t.as == db::SyncAs::Record) {
            return uid();
        }
        if (t.as != db::SyncAs::Key) {
            return word();
        }
        for (const auto& ref : db::k_sync_references) {
            if (ref.table == table && ref.in == db::RefIn::Setting && one_in(3)) {
                return std::string(ref.field);
            }
        }
        std::string out;
        for (auto columns = t.key; !columns.empty();) {
            const auto column = db::take_key_column(columns);
            out += out.empty() ? "" : "/";
            out += db::column_reference(table, column) != nullptr ? uid()
                   : column == db::k_filename_column              ? uid() + ".png"
                                                                  : word();
        }
        return out;
    }

    sync::RecordId record(std::string_view table) { return {std::string(table), key(table)}; }
    /// A record of some table that syncs.
    sync::RecordId record()
    {
        if (!often.empty() && one_in(3)) {
            return record(one_of(often));
        }
        for (;;) {
            if (const auto& t = one_of(db::k_sync_tables); db::syncs_as_records(t.table)) {
                return record(t.table);
            }
        }
    }

    sync::FileCounts counts()
    {
        sync::FileCounts out;
        for (auto n = below(4); n > 0; --n) {
            out[one_of(machines)] = static_cast<std::int64_t>(1 + below(1000));
        }
        return out;
    }

    /// What ``field`` of ``id`` may hold: JSON with names in it where the
    /// field has any.
    nlohmann::json value(const sync::RecordId& id, const db::SyncColumn& column)
    {
        const auto* owner = db::column_reference(id.table, column.name);
        if (column.nullable && one_in(4)) {
            return nullptr;
        }
        if (owner != nullptr) {
            return key(owner->target);
        }
        if (column.kind == db::ColumnKind::Text) {
            return db::is_json_column(id.table, column.name) && !one_in(4) ? json_text(id, column.name) : text();
        }
        return number(column.kind);
    }

    nlohmann::json number(db::ColumnKind kind)
    {
        if (kind == db::ColumnKind::Real) {
            static constexpr std::array reals{0.0, 1.0, -2.5, 0.1, 1e300, 5e-324};
            return one_of(reals);
        }
        static constexpr std::array<std::int64_t, 5> numbers{0, 1, -7, std::numeric_limits<std::int64_t>::max(),
                                                             std::numeric_limits<std::int64_t>::min()};
        return one_of(numbers);
    }

    /// JSON as text, with every name ``field`` of ``id`` may have.
    std::string json_text(const sync::RecordId& id, std::string_view field)
    {
        using nlohmann::json;
        json out{{"title", text()}, {"size", 1.5}};
        for (const auto& ref : db::k_sync_references) {
            if (ref.table != id.table) {
                continue;
            }
            if (ref.in == db::RefIn::Setting && ref.field == id.key) {
                return (one_in(3) ? json(nullptr) : json(key(ref.target))).dump();
            }
            const auto path = ref.field.substr(ref.field.find('.') + 1);
            const std::string member(path.substr(0, path.find('.')));
            if (ref.field.substr(0, ref.field.find('.')) != field) {
                continue;
            }
            for (auto n = below(4); n > 0; --n) {
                if (ref.in == db::RefIn::JsonKeys) {
                    out[member][key(ref.target)] = text();
                } else if (ref.in == db::RefIn::JsonMembers) {
                    out[member].push_back(one_in(3) ? json{{"kind", "next"}}
                                                    : json{{std::string(path.substr(path.find('.') + 1)),
                                                            key(ref.target)}});
                }
            }
        }
        return out.dump();
    }

    /// Rows of ``part``, each its own.
    nlohmann::json rows(std::string_view part)
    {
        using nlohmann::json;
        const auto& known = db::sync_columns().parts.find(part)->second;
        json names = json::array();
        for (const auto& column : known.columns) {
            names.push_back(column.name);
        }
        json out = json::array();
        for (std::size_t n = below(6); n > 0; --n) {
            json row = json::array();
            for (const auto& column : known.columns) {
                row.push_back(column.kind == db::ColumnKind::Text      ? json(text())
                              : column.kind == db::ColumnKind::Integer ? json(n)
                                                                       : number(column.kind));
            }
            out.push_back(std::move(row));
        }
        return {{"columns", std::move(names)}, {"rows", std::move(out)}};
    }

    sync::WordChanges words(const sync::FileId& file, const sync::FileCounts& seen)
    {
        sync::WordChanges out;
        auto& order = out.order.emplace();
        for (auto n = below(4); n > 0; --n) {
            if (auto added = word(); std::ranges::find(order, added) == order.end()) {
                if (one_in(2)) {
                    out.added.insert(added);
                }
                order.push_back(std::move(added));
            }
        }
        for (auto n = below(3); n > 0; --n) {
            auto marks = seen;
            if (file.sequence > 1) {
                marks[file.machine] = file.sequence - 1;
            }
            if (auto removed = word(); !marks.empty() && std::ranges::find(order, removed) == order.end()) {
                out.removed.emplace(std::move(removed), std::move(marks));
            }
        }
        if (out.added.empty() && !out.removed.empty() && one_in(3)) {
            out.order.reset();
        }
        return out;
    }

    /// What ``file``, whose writer had ``seen``, may say of ``id``.
    sync::RecordChanges changes(const sync::RecordId& id, const sync::FileId& file, const sync::FileCounts& seen)
    {
        sync::RecordChanges out;
        out.created = one_in(2);
        const auto* parent = db::parent_reference(id.table);
        const auto here = [&] { return out.created ? !one_in(20) : one_in(3); };
        for (const auto& [name, column] : db::sync_columns().fields.find(id.table)->second) {
            if (!here()) {
                continue;
            }
            if (db::is_word_list(id.table, name)) {
                out.words.emplace(name, words(file, seen));
            } else if (!out.created && parent != nullptr && parent->field == name && one_in(2)) {
                out.fields[name] = {nullptr, true};
            } else {
                out.fields[name].value = value(id, column);
            }
        }
        for (const auto& part : db::parts_of(id.table)) {
            if (here()) {
                out.fields[std::string(part.table)].value = rows(part.table);
            }
        }
        const bool said = out.created || !out.words.empty()
                          || std::ranges::any_of(out.fields, [](const auto& f) { return !f.second.cut; });
        out.touched = !said && (out.fields.empty() || one_in(2));
        return out;
    }

    /// What a deleted ``id`` may have been tied to.
    sync::Ties ties(const sync::RecordId& id)
    {
        sync::Ties out;
        for (const auto& ref : db::owner_references(id.table)) {
            const auto in_key = db::key_column_value(id.table, id.key, ref.field);
            if (!in_key.empty() || ref.required || one_in(2)) {
                out.owners[std::string(ref.field)] = {std::string(ref.target),
                                                      in_key.empty() ? key(ref.target) : std::string(in_key)};
            }
        }
        for (auto n = below(4); n > 0; --n) {
            out.names.insert(record());
        }
        return out;
    }

    /// Media files as a file declares them.
    std::vector<db::MediaDigest> media()
    {
        std::vector<db::MediaDigest> out;
        for (auto n = below(4); n > 0; --n) {
            const auto& f = one_of(db::k_sync_files);
            out.push_back({std::string(f.folder) + "/" + (f.per_owner ? uid() + "/" : "") + uid() + ".png",
                           static_cast<std::int64_t>(below(1'000'000)), uid() + uid(), std::nullopt});
        }
        std::ranges::sort(out, {}, &db::MediaDigest::path);
        const auto [twice, end] = std::ranges::unique(out, {}, &db::MediaDigest::path);
        out.erase(twice, end);
        return out;
    }

    /// What the computer of ``first`` may send in one go, from that file on:
    /// some files, a delete in the first of them, each record in one.
    std::vector<sync::FileChanges> capture(const sync::FileId& first)
    {
        const auto& machine = first.machine;
        const auto size = 1 + below(4);
        const auto parts = below(size + 1);
        const auto counter = static_cast<std::int64_t>(1 + below(1000));
        auto seen = counts();
        seen.erase(machine);
        std::set<sync::RecordId> said;
        const auto another = [&] {
            for (;;) {
                if (auto id = record(); said.insert(id).second) {
                    return id;
                }
            }
        };
        std::vector<sync::FileChanges> out;
        for (std::size_t i = 0; i < size; ++i) {
            const auto at = static_cast<std::int64_t>(i);
            auto& file = out.emplace_back();
            file.file = {machine, first.sequence + at};
            file.last = first.sequence + static_cast<std::int64_t>(size) - 1;
            file.counter = counter + at;
            file.seen = seen;
            file.media = media();
            if (i < parts) {
                file.deleted = {first, seen, static_cast<int>(i) + 1, static_cast<int>(parts), {}};
                for (auto n = 1 + below(3); n > 0; --n) {
                    const auto id = another();
                    file.deleted->records.emplace(id, ties(id));
                }
            }
            for (auto n = below(6); n > 0; --n) {
                const auto id = another();
                file.records.emplace(id, changes(id, file.file, seen));
            }
        }
        return out;
    }

private:
    std::mt19937_64 random_;
};

}  // namespace seventhslide::test
