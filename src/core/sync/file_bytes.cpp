#include "seventhslide/sync/file_bytes.hpp"

#include "checked_json.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <set>
#include <utility>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

/// The largest media file that is declared, 4 TiB: a sum of a million sizes
/// is still a number.
constexpr std::int64_t k_largest_media_file = std::int64_t{1} << 42;

[[noreturn]] void refuse_file(const FileName& file, const std::string& why)
{
    throw RefusedFile("The " + std::string(file.kind) + " " + file.name + " was refused: " + why);
}

/// ``read()``, what it refuses said as ``file`` being refused.
template <typename Read>
auto refusing(const FileName& file, Read read)
{
    try {
        return read();
    } catch (const std::invalid_argument& ex) {
        refuse_file(file, ex.what());
    }
}

/// Whether only the label of a file of ``format`` and ``schema`` is read here.
/// Refuses an earlier one: every computer of a library reads the same, and
/// this one cannot say what a reader of that format or schema took.
bool is_later(int format, int schema)
{
    if (format < k_change_file_format) {
        refuse("It is of an earlier format than this SeventhSlide reads");
    }
    if (format > k_change_file_format || schema > db::k_schema_version) {
        return true;
    }
    if (schema < db::k_schema_version) {
        refuse("It is of an earlier library than this SeventhSlide reads");
    }
    return false;
}

bool is_later(const FileLabel& label)
{
    return is_later(label.format, label.schema);
}

/// Whether ``time`` is of the form ``now_utc`` gives.
bool is_time(std::string_view time)
{
    constexpr std::string_view form = "0000-00-00T00:00:00Z";
    return std::ranges::equal(time, form, [](char c, char f) { return f == '0' ? c >= '0' && c <= '9' : c == f; });
}

/// Whether a media file at ``path`` keeps its name in the database.
bool has_kept_name(std::string_view path)
{
    while (!path.empty()) {
        const auto name = path.substr(0, path.find('/'));
        if (!is_kept_text(name)) {
            return false;
        }
        path.remove_prefix(std::min(path.size(), name.size() + 1));
    }
    return true;
}

json media_to_json(const db::MediaDigest& media)
{
    return {{"path", media.path}, {"size", media.size}, {"root", media.root}};
}

/// ``later``: of a file whose label alone is read.
std::vector<db::MediaDigest> media_from_json(const json& entries, bool later)
{
    std::vector<db::MediaDigest> out;
    std::string before;
    for (const auto& entry : entries) {
        if (!later) {
            hold_to(entry, {"path", "size", "root"});
        }
        db::MediaDigest m{text_of(member(entry, "path")), number_in(entry, "size", 0, k_largest_media_file + 1),
                          text_of(member(entry, "root")), std::nullopt};
        if (m.path <= before) {
            refuse("A media file out of its order, or declared twice: " + seventhslide::json::brief(json(m.path)));
        }
        before = m.path;
        if (!is_fingerprint(m.root)) {
            refuse("No root of a media file: " + seventhslide::json::brief(json(m.root)));
        }
        const std::string_view folder = std::string_view(m.path).substr(0, m.path.find('/'));
        if (later && std::ranges::find(db::k_sync_files, folder, &db::SyncFile::folder) == db::k_sync_files.end()) {
            continue;
        }
        if (!db::is_sync_media_path(m.path) || !has_kept_name(m.path)) {
            refuse("No media file of a library: " + seventhslide::json::brief(json(m.path)));
        }
        out.push_back(std::move(m));
    }
    return out;
}

/// The label of ``body``, which must be that of ``file`` of ``library``.
FileLabel label_from_json(const json& body, std::string_view library, const FileId& file)
{
    if (!body.is_object()) {
        refuse("It is no change file");
    }
    constexpr std::int64_t most = 1'000'000;
    FileLabel out;
    out.format = static_cast<int>(number_in(body, "format", 0, most));
    out.schema = static_cast<int>(number_in(body, "schema", 0, most));
    const bool later = is_later(out);
    out.origin = {text_of(member(body, "library")), text_of(member(body, "computer")), text_of(member(body, "time"))};
    out.file = {text_of(member(body, "machine")), number_in(body, "sequence", 1, k_max_sequence)};
    if (out.origin.library != library || out.file != file) {
        refuse("It says it is another file");
    }
    if (!out.origin.computer.empty() && !is_computer_name(out.origin.computer)) {
        refuse("It names its computer by no name one may go by");
    }
    if (!is_time(out.origin.time)) {
        refuse("It says no time");
    }
    if (!is_library_uid(library) || !is_machine_id(file.machine)) {
        refuse("It names no library, or no computer");
    }
    out.last = number_in(body, "last", file.sequence,
                         std::min(file.sequence + k_most_files_in_one_go, k_max_sequence));
    out.counter = number_in(body, "counter", 1, k_max_counter);
    if (const auto* seen = held(body, "seen", json::value_t::object)) {
        out.seen = counts_from_json(*seen);
    }
    if (out.seen.contains(file.machine)) {
        refuse("Its writer says it has seen its own files");
    }
    if (const auto* media = held(body, "media", json::value_t::array)) {
        out.media = media_from_json(*media, later);
    }
    return out;
}

/// The library's own uid is what tells its computers whose files they take.
void check_library_uid(const RecordId& id, const RecordChanges& change, const std::string& library)
{
    const auto value = change.fields.find("value");
    if (db::is_the_librarys_uid(id.table, id.key)
        && (value != change.fields.end() ? value->second.value != library : change.created)) {
        refuse("It gives the library another uid");
    }
}

DeletedRecords deleted_from_body(const json& body, const FileLabel& label)
{
    hold_to(body, {"part", "parts", "records"});
    DeletedRecords out;
    out.seen = label.seen;
    out.part = static_cast<int>(number_in(body, "part", 1, k_most_files_in_one_go + 1));
    out.parts = static_cast<int>(number_in(body, "parts", out.part, k_most_files_in_one_go + 1));
    out.first = {label.file.machine, label.file.sequence - out.part + 1};
    if (out.first.sequence < 1 || out.parts - out.part > label.last - label.file.sequence) {
        refuse("Its delete is in more files than its writer sent");
    }
    const auto* records = held(body, "records", json::value_t::array);
    if (records == nullptr) {
        refuse("Its delete holds nothing");
    }
    for (const auto& entry : *records) {
        const auto [id, ties] = deleted_from_json(entry);
        if (db::is_the_librarys_uid(id.table, id.key)) {
            refuse("It deletes the library's uid");
        }
        if (!out.records.emplace(id, ties).second) {
            refuse("A record deleted twice: " + seventhslide::json::brief(json{id.table, id.key}));
        }
    }
    return out;
}

/// What ``body`` says, a file of this format and schema.
FileChanges changes_from_json(json body, const FileLabel& label)
{
    hold_to(body, {"format", "schema", "library", "computer", "time", "machine", "sequence", "last", "counter",
                   "seen", "media", "records", "deleted"});
    FileChanges out{label.file, label.last, label.counter, label.seen, {}, std::nullopt, label.media};
    if (auto* records = held(body, "records", json::value_t::array)) {
        for (auto& entry : *records) {
            auto [id, change] = record_from_json(std::move(entry), out.file, out.seen);
            check_library_uid(id, change, label.origin.library);
            if (!out.records.emplace(id, std::move(change)).second) {
                refuse("A record written twice: " + seventhslide::json::brief(json{id.table, id.key}));
            }
        }
    }
    if (const auto deleted = body.find("deleted"); deleted != body.end()) {
        out.deleted = deleted_from_body(*deleted, label);
    }
    return out;
}

json to_json(const FileOrigin& origin, const FileChanges& changes)
{
    json out{{"format", k_change_file_format},
             {"schema", db::k_schema_version},
             {"library", origin.library},
             {"computer", origin.computer},
             {"time", origin.time},
             {"machine", changes.file.machine},
             {"sequence", changes.file.sequence},
             {"last", changes.last},
             {"counter", changes.counter}};
    if (!changes.seen.empty()) {
        out["seen"] = changes.seen;
    }
    for (const auto& media : changes.media) {
        out["media"].push_back(media_to_json(media));
    }
    for (const auto& [id, change] : changes.records) {
        out["records"].push_back(record_to_json(id, change));
    }
    if (const auto& deleted = changes.deleted) {
        json records = json::array();
        for (const auto& [id, ties] : deleted->records) {
            records.push_back(deleted_to_json(id, ties));
        }
        out["deleted"] = {{"part", deleted->part}, {"parts", deleted->parts}, {"records", std::move(records)}};
    }
    return out;
}

/// The body of a file, as the one thing every reader takes it for.
json parse_body(std::string_view body)
{
    if (body.find('\0') != std::string_view::npos) {
        refuse("It goes on after its end");  // where the parser stops
    }
    auto out = seventhslide::json::parse_limited(body, seventhslide::json::k_max_depth);
    if (!out) {
        refuse("It is not JSON");
    }
    if (seventhslide::json::repeats_a_member(body)) {
        refuse("It says one thing twice");
    }
    return std::move(*out);
}

/// ``read_signed``, of a file whose writer's key is ``key``.
SignedFile read_from(const FileName& name, const crypto::PublicKey& key, std::string_view text)
{
    auto read = read_signed(name, text);
    if (read.key != key) {
        // Anyone can sign what they changed, so this says nothing of the file
        // its writer made.
        throw DamagedFile("The " + std::string(name.kind) + " " + name.name
                          + " is damaged: it is signed with a key that is not its computer's.");
    }
    return read;
}

}  // namespace

FileName change_file_name(std::string_view library, const FileId& file)
{
    return {"change file", std::string(library) + "/" + file.machine + "/" + std::to_string(file.sequence)};
}

ReadChangeFile read_change_file(std::string_view library, const FileId& file, const crypto::PublicKey& key,
                                std::string_view text)
{
    const auto name = change_file_name(library, file);
    auto read = read_from(name, key, text);
    return refusing(name, [&] {
        auto body = parse_body(read.body);
        ReadChangeFile out{label_from_json(body, library, file), std::nullopt, std::move(read.stamp)};
        if (!is_later(out.label)) {
            out.changes = changes_from_json(std::move(body), out.label);
        }
        return out;
    });
}

FileLabel read_change_file_label(std::string_view library, const FileId& file, const crypto::PublicKey& key,
                                 std::string_view text)
{
    const auto name = change_file_name(library, file);
    const auto read = read_from(name, key, text);
    return refusing(name, [&] { return label_from_json(parse_body(read.body), library, file); });
}

std::string write_change_file(const FileOrigin& origin, const FileChanges& changes, const crypto::SigningKey& key)
{
    const auto name = change_file_name(origin.library, changes.file);
    std::string text;
    try {
        text = sign_file(name, to_json(origin, changes).dump(), key);
    } catch (const json::exception& ex) {
        refuse_file(name, ex.what());  // a text that is not UTF-8
    }
    if (std::cmp_greater(text.size(), k_largest_store_file)) {
        refuse_file(name, "It is larger than any file of a library");
    }
    if (read_change_file(origin.library, changes.file, key.public_key(), text).changes != changes) {
        refuse_file(name, "It would not be read as it was written");
    }
    return text;
}

std::size_t entry_size(const db::MediaDigest& media)
{
    return media_to_json(media).dump().size();
}

void check_capture(const std::vector<FileChanges>& files)
{
    const auto& first = files.at(0);
    const FileName name{"capture that begins with change file",
                        first.file.machine + "/" + std::to_string(first.file.sequence)};
    const auto parts = static_cast<std::size_t>(std::ranges::count_if(
        files, [](const FileChanges& file) { return file.deleted.has_value(); }));
    const bool cut_short = parts > 0 && first.deleted && std::cmp_less(parts, first.deleted->parts);
    std::set<RecordId> records;
    refusing(name, [&] {
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto& file = files[i];
            const auto at = static_cast<std::int64_t>(i);
            if (file.file != FileId{first.file.machine, first.file.sequence + at}
                || file.last != files.back().file.sequence || file.counter != first.counter + at
                || file.seen != first.seen) {
                refuse("Its files are not of one go");
            }
            if (file.deleted.has_value() != (i < parts)
                || (file.deleted
                    && (file.deleted->part != at + 1 || file.deleted->parts != first.deleted->parts))) {
                refuse("Its delete is not in its first files, one after another");
            }
            if (cut_short && !file.deleted && !(file.records.empty() && file.media.empty())) {
                refuse("It goes on after a delete that is not all there");
            }
            const auto add = [&records](const RecordId& id) {
                if (!records.insert(id).second) {
                    refuse("It says two things of a record: " + seventhslide::json::brief(json{id.table, id.key}));
                }
            };
            if (file.deleted) {
                std::ranges::for_each(file.deleted->records, add, &std::pair<const RecordId, Ties>::first);
            }
            std::ranges::for_each(file.records, add, &std::pair<const RecordId, RecordChanges>::first);
        }
    });
}

}  // namespace seventhslide::sync
