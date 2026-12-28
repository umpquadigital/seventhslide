#include "seventhslide/sync/snapshot_state.hpp"

#include "checked_json.hpp"
#include "media_json.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "signed_body.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <utility>

namespace seventhslide::sync {

using detail::LineKind;
using detail::LinePlace;
using nlohmann::json;

namespace {

LinePlace place_of(LineKind kind, const FileId& file)
{
    return {kind, file.machine, {}, file.sequence};
}

// Writing.

/// What is written around one thing a line says, at most.
constexpr std::size_t k_around = 512;

/// One record's lines: as few as hold it at some ``line_bytes`` each, and one
/// of its own for what is larger.
class RecordLines {
public:
    using Emit = std::function<void(json said)>;

    RecordLines(const RecordId& id, std::size_t line_bytes, Emit on_line)
        : named_{{"table", id.table}, {"key", id.key}}
        , frame_(named_.dump().size() + k_around)
        , line_bytes_(line_bytes)
        , emit_(std::move(on_line))
        , said_(named_)
        , bytes_(frame_)
    {
    }

    /// Where to say something of ``bytes`` as JSON.
    json& room_for(std::size_t bytes)
    {
        if (said_.size() > named_.size() && bytes_ + bytes > line_bytes_) {
            end();
        }
        bytes_ += bytes;
        return said_;
    }

    /// How long what is said in one piece may be, for a line that others take.
    [[nodiscard]] std::size_t most() const { return static_cast<std::size_t>(k_largest_store_file) - frame_; }

    void end()
    {
        if (said_.size() > named_.size()) {
            emit_(std::move(said_));
        }
        said_ = named_;
        bytes_ = frame_;
    }

private:
    json named_;
    std::size_t frame_;
    std::size_t line_bytes_;
    Emit emit_;
    json said_;
    std::size_t bytes_;
};

json written_to_json(const WrittenBy& by, json value)
{
    return json::array({by.file.machine, by.file.sequence, by.counter, std::move(value)});
}

void write_owners(RecordLines& lines, const RecordState& record)
{
    for (const auto& [field, writes] : record.owners) {
        for (const auto& [machine, write] : writes) {
            auto said = written_to_json(write.by, write.value);
            lines.room_for(said.dump().size() + k_around)["owners"][field].push_back(std::move(said));
        }
    }
}

/// What one file wrote together, as far as a line holds it.
void write_fields(RecordLines& lines, const RecordValues& values)
{
    std::map<WrittenBy, std::vector<std::string>> by_file;
    for (const auto& [field, write] : values.fields) {
        by_file[write.by].push_back(field);
    }
    for (const auto& [by, fields] : by_file) {
        const auto empty = written_to_json(by, json::object());
        for (const auto& field : fields) {
            const auto& value = values.fields.at(field).value;
            auto& groups = lines.room_for(value.dump().size() + k_around)["fields"];
            if (groups.empty() || groups.back()[0] != empty[0] || groups.back()[1] != empty[1]
                || groups.back()[2] != empty[2]) {
                groups.push_back(empty);
            }
            groups.back()[3][field] = value;
        }
    }
}

/// ``counts``, the marks of kind ``kind`` on ``word``: in as many pieces as it
/// takes, cut between computers, each in a line of its own. One file held a word
/// with its marks, but many files may have marked it.
void write_marks(RecordLines& lines, const std::string& field, const std::string& word, const char* kind,
                 const FileCounts& counts)
{
    const auto alone = json(word).dump().size() + k_around;
    json said = json::object();
    auto bytes = alone;
    const auto say = [&] {
        lines.room_for(bytes)["words"][field][kind][word].update(said);
        said = json::object();
        bytes = alone;
    };
    for (const auto& [machine, count] : counts) {
        const auto mark = machine.size() + std::to_string(count).size() + 4;
        if (said.size() == k_most_computers || (!said.empty() && bytes + mark > lines.most())) {
            say();
            lines.end();
        }
        said[machine] = count;
        bytes += mark;
    }
    if (!said.empty()) {
        say();
    }
}

void write_words(RecordLines& lines, const RecordValues& values)
{
    for (const auto& [field, list] : values.words) {
        for (const auto& [word, marks] : list.words) {
            write_marks(lines, field, word, "added", marks.added);
            write_marks(lines, field, word, "removed", marks.removed);
        }
        if (list.order) {
            auto said = written_to_json(list.order->by, list.order->words);
            const auto bytes = said.dump().size() + k_around;
            lines.room_for(bytes)["words"][field]["order"] = std::move(said);
        }
    }
}

/// ``counts``, what the writer of ``file`` had, without that file.
void write_seen(json& said, FileCounts counts, const FileId& file)
{
    counts.erase(file.machine);
    if (!counts.empty()) {
        said["seen"] = std::move(counts);
    }
}

// Reading.

class StateReader {
public:
    StateReader(const SnapshotLabel& label, const HeldContent& held)
        : label_(label)
        , held_(held)
    {
        for (const auto& [machine, files] : label.files) {
            state_.absorbed.emplace(machine, files.count);
            state_.built_on.emplace(machine, files.built_on);
        }
        state_.greatest_counter = label.counter;
    }

    void read_part(std::string_view text);
    /// The state, once every part is read.
    ReplicatedState finish();

private:
    void read_line(const json& line);
    /// Whether ``line`` is a content that is here, and is named here by a record
    /// that names it in this snapshot: one for each part it is named as.
    bool is_held(std::string_view line);
    void read_context(const json& said);
    void read_record(const json& said);
    void read_created(const json& said, const RecordId& id, RecordState& record);
    void read_owners(const json& said, const RecordId& id, RecordState& record);
    void read_fields(const json& said, const RecordId& id, RecordValues& values);
    void read_words(const json& said, const RecordId& id, RecordValues& values);
    void read_delete(const json& said);
    void read_delete_part(const json& said);
    void read_content(const json& said);
    void read_media(const json& said);

    /// The next line is at ``place``: after the last, or, of a record that goes
    /// on, there too.
    void come_to(LinePlace place);
    /// Refuses a file the snapshot does not hold.
    void check_here(const FileId& file) const;
    FileId file_from(const json& said) const;
    /// What a file wrote, all of ``entry`` but the value.
    WrittenBy written_by(const json& entry) const;
    /// What the rules ask of ``file`` is what it had seen, so that must be here.
    void ask_context(const FileId& file) const;
    std::int64_t counter_from(const json& j) const { return number_of(j, "counter", 1, label_.counter + 1); }

    const SnapshotLabel& label_;
    const HeldContent& held_;
    ReplicatedState state_;
    std::optional<LinePlace> last_;
    /// The contents that fields name, not come yet: by SHA-256, then by the part
    /// each is the rows of, one record that names it.
    std::map<std::string, std::map<std::string, RecordId>> contents_asked_;
};

using seventhslide::sync::refuse;

[[noreturn]] void refuse(const RecordId& id, const std::string& why)
{
    refuse(id.table + " " + seventhslide::json::brief(json(id.key)) + " " + why);
}

/// ``file`` created ``id``, or wrote what it holds: each such file touches it.
void check_touched(const RecordId& id, const RecordState& record, const FileId& file)
{
    if (!saw(record.touches, file)) {
        refuse(id, "is written by a file that did not touch it");
    }
}

/// What the writer of ``file`` is said to have had, that file included.
FileCounts seen_from(const json& said, const FileId& file)
{
    FileCounts out;
    if (const auto* seen = held(said, "seen", json::value_t::object)) {
        out = counts_from_json(*seen);
    }
    if (!out.emplace(file.machine, file.sequence).second) {
        refuse("A file's writer had seen its own files");
    }
    return out;
}

void StateReader::come_to(LinePlace place)
{
    if (last_ && !(*last_ < place) && !(place == *last_ && place.kind == LineKind::Record)) {
        refuse("A line out of its order, or said twice");
    }
    last_ = std::move(place);
}

void StateReader::check_here(const FileId& file) const
{
    if (!saw(state_.absorbed, file)) {
        refuse("It holds no file " + std::to_string(file.sequence) + " of "
               + seventhslide::json::brief(json(file.machine)));
    }
}

FileId StateReader::file_from(const json& said) const
{
    FileId out{text_of(member(said, "machine")), number_in(said, "sequence", 1, k_max_sequence)};
    check_here(out);
    return out;
}

WrittenBy StateReader::written_by(const json& entry) const
{
    if (!entry.is_array() || entry.size() != 4) {
        refuse("Not what a file wrote: " + seventhslide::json::brief(entry));
    }
    WrittenBy out{counter_from(entry[2]), {text_of(entry[0]), number_of(entry[1], "sequence", 1, k_max_sequence)}};
    check_here(out.file);
    return out;
}

void StateReader::ask_context(const FileId& file) const
{
    if (!state_.contexts.contains(file)) {
        refuse("It does not say what file " + std::to_string(file.sequence) + " of " + file.machine + " had seen");
    }
}

void StateReader::read_part(std::string_view text)
{
    while (!text.empty()) {
        const auto end = text.find('\n');
        if (end == std::string_view::npos) {
            refuse("A part ends within a line");
        }
        if (const auto line = text.substr(0, end); !is_held(line)) {
            read_line(parse_body(line));
        }
        text.remove_prefix(end + 1);
    }
}

bool StateReader::is_held(std::string_view line)
{
    constexpr std::string_view begin = R"({"content":)";
    if (!held_ || !line.starts_with(begin) || !line.ends_with('}')) {
        return false;
    }
    // Of the very text that came: with that of a content here, it is that one.
    const auto fingerprint = crypto::sha256_hex(line.substr(begin.size(), line.size() - begin.size() - 1));
    const auto asked = contents_asked_.find(fingerprint);
    if (asked == contents_asked_.end() || !std::ranges::all_of(asked->second, [&](const auto& named) {
            return held_(named.second, named.first, fingerprint);
        })) {
        return false;
    }
    come_to({LineKind::Content, fingerprint, {}, 0});
    contents_asked_.erase(asked);
    return true;
}

void StateReader::read_line(const json& line)
{
    if (!line.is_object() || line.size() != 1) {
        refuse("Not a line that says one thing: " + seventhslide::json::brief(line));
    }
    const auto only = line.begin();
    const auto& kind = only.key();
    const auto& said = only.value();
    if (!said.is_object()) {
        refuse("A line that says nothing: " + seventhslide::json::brief(line));
    }
    if (kind == "context") {
        read_context(said);
    } else if (kind == "record") {
        read_record(said);
    } else if (kind == "delete") {
        read_delete(said);
    } else if (kind == "delete_part") {
        read_delete_part(said);
    } else if (kind == "content") {
        read_content(said);
    } else if (kind == "media") {
        read_media(said);
    } else {
        refuse("A line this format does not have: " + seventhslide::json::brief(json(kind)));
    }
}

void StateReader::read_context(const json& said)
{
    hold_to(said, {"machine", "sequence", "seen"});
    const auto file = file_from(said);
    come_to(place_of(LineKind::Context, file));
    state_.contexts.emplace(file, seen_from(said, file));
}

void StateReader::read_record(const json& said)
{
    hold_to(said, {"table", "key", "created", "touched", "owners", "fields", "words"});
    const auto id = record_id_from_json(said);
    come_to({LineKind::Record, id.table, id.key, 0});
    if (said.size() == 2) {
        refuse(id, "is said nothing of");
    }
    auto& record = state_.records[id];
    auto& values = state_.values[id];
    read_created(said, id, record);
    if (const auto* touched = held(said, "touched", json::value_t::object)) {
        if (!record.touches.empty()) {
            refuse(id, "is said twice who touched it");
        }
        record.touches = counts_from_json(*touched);
        for (const auto& [machine, sequence] : record.touches) {
            check_here({machine, sequence});
        }
    }
    read_owners(said, id, record);
    read_fields(said, id, values);
    read_words(said, id, values);
}

void StateReader::read_created(const json& said, const RecordId& id, RecordState& record)
{
    const auto* created = held(said, "created", json::value_t::object);
    if (created == nullptr) {
        return;
    }
    if (!record.last_creates.empty()) {
        refuse(id, "is said twice who created it");
    }
    for (const auto& [machine, files] : created->items()) {
        if (!files.is_array() || files.size() != 2) {
            refuse(id, "is created by no first and last file: " + seventhslide::json::brief(files));
        }
        const auto first = number_of(files[0], "first create", 1, k_max_sequence);
        const FileId last{machine, number_of(files[1], "last create", first, k_max_sequence)};
        check_here(last);
        ask_context(last);
        record.first_creates.emplace(machine, first);
        record.last_creates.emplace(machine, last.sequence);
    }
}

void StateReader::read_owners(const json& said, const RecordId& id, RecordState& record)
{
    const auto* owners = held(said, "owners", json::value_t::object);
    if (owners == nullptr) {
        return;
    }
    for (const auto& [field, writes] : owners->items()) {
        if (db::column_reference(id.table, field) == nullptr) {
            refuse(id, "names no owner in " + seventhslide::json::brief(json(field)));
        }
        if (!writes.is_array() || writes.empty()) {
            refuse(id, "is said to have owners, and none is: " + seventhslide::json::brief(writes));
        }
        const std::string in_key(db::key_column_value(id.table, id.key, field));
        for (const auto& entry : writes) {
            const auto by = written_by(entry);
            ask_context(by.file);
            if (in_key.empty()) {
                check_value(id, field, entry[3]);
            } else if (entry[3] != in_key) {
                refuse(id, "has another owner than its key names");
            }
            if (!record.owners[field].emplace(by.file.machine, FieldWrite{entry[3], by}).second) {
                refuse(id, "is said twice whom one computer gave it to");
            }
        }
    }
}

void StateReader::read_fields(const json& said, const RecordId& id, RecordValues& values)
{
    const auto* groups = held(said, "fields", json::value_t::array);
    if (groups == nullptr) {
        return;
    }
    for (const auto& entry : *groups) {
        const auto by = written_by(entry);
        if (!entry[3].is_object() || entry[3].empty()) {
            refuse(id, "is written nothing: " + seventhslide::json::brief(entry[3]));
        }
        for (const auto& [field, value] : entry[3].items()) {
            if (db::column_reference(id.table, field) != nullptr) {
                refuse(id, "has an owner among its fields");
            }
            if (!db::is_part_of(field, id.table)) {
                check_value(id, field, value);
            } else if (value.is_string() && is_fingerprint(value.get_ref<const std::string&>())) {
                contents_asked_[value.get<std::string>()].emplace(field, id);
            } else {
                refuse(id, "names no content: " + seventhslide::json::brief(value));
            }
            if (db::keeps_both(id.table, field)) {
                ask_context(by.file);
            }
            if (!values.fields.emplace(field, FieldWrite{value, by}).second) {
                refuse(id, "is said twice what is in " + seventhslide::json::brief(json(field)));
            }
        }
    }
}

void StateReader::read_words(const json& said, const RecordId& id, RecordValues& values)
{
    const auto* lists = held(said, "words", json::value_t::object);
    if (lists == nullptr) {
        return;
    }
    for (const auto& [field, list] : lists->items()) {
        if (!db::is_word_list(id.table, field)) {
            refuse(id, "has words in " + seventhslide::json::brief(json(field)) + ", which is no list of them");
        }
        hold_to(list, {"added", "removed", "order"});
        if (list.empty()) {
            refuse(id, "is said nothing of its words");
        }
        auto& into = values.words[field];
        const auto check_word = [&id](std::string_view word) {
            if (!is_kept_word(word)) {
                refuse(id, "holds a word that is not kept as it is");
            }
        };
        for (const auto* kind : {"added", "removed"}) {
            const auto* words = held(list, kind, json::value_t::object);
            if (words == nullptr) {
                continue;
            }
            for (const auto& [word, counts] : words->items()) {
                check_word(word);
                const auto files = counts_from_json(counts);
                if (files.empty()) {
                    refuse(id, "holds a word that no file marked");
                }
                auto& marks = into.words[word];
                const bool adds = kind == std::string_view("added");
                for (const auto& [machine, sequence] : files) {
                    // A remove may say that it saw what is not written yet.
                    if (adds) {
                        check_here({machine, sequence});
                    }
                    if (!(adds ? marks.added : marks.removed).emplace(machine, sequence).second) {
                        refuse(id, "is said twice who marked a word");
                    }
                }
            }
        }
        if (const auto order = list.find("order"); order != list.end()) {
            if (into.order) {
                refuse(id, "is said twice how its words are ordered");
            }
            into.order = WordOrder{{}, written_by(*order)};
            if (!(*order)[3].is_array()) {
                refuse(id, "has no order of its words: " + seventhslide::json::brief((*order)[3]));
            }
            for (const auto& word : (*order)[3]) {
                check_word(into.order->words.emplace_back(text_of(word)));
            }
        }
    }
}

void StateReader::read_delete(const json& said)
{
    hold_to(said, {"machine", "sequence", "parts", "seen"});
    const auto id = file_from(said);
    come_to(place_of(LineKind::Delete, id));
    const auto parts = static_cast<int>(number_in(said, "parts", 1, k_most_files_in_one_go + 1));
    state_.deletes.emplace(id, Delete{seen_from(said, id), parts, {}});
}

void StateReader::read_delete_part(const json& said)
{
    hold_to(said, {"machine", "sequence", "part", "records"});
    const auto id = file_from(said);
    if (last_ != place_of(LineKind::Delete, id)) {
        refuse("A part of a delete that is not after it");
    }
    auto& deleted = state_.deletes.at(id);
    // As a computer's files are here from its first, so are a delete's parts.
    const auto next = static_cast<std::int64_t>(deleted.parts_here.size()) + 1;
    const auto end = std::min<std::int64_t>(next, deleted.parts) + 1;
    const auto number = static_cast<int>(number_in(said, "part", next, end));
    DeletePart part{{id.machine, id.sequence + number - 1}, {}};
    check_here(part.file);
    ask_context(part.file);
    const auto* records = held(said, "records", json::value_t::array);
    if (records == nullptr) {
        refuse("A part of a delete that names nothing");
    }
    part.records = deleted_records_from_json(*records);
    for (const auto& [record, ties] : part.records) {
        state_.records[record].deleted_by.emplace(id, number);
        state_.values.try_emplace(record);
    }
    deleted.parts_here.emplace(number, std::move(part));
}

void StateReader::read_content(const json& said)
{
    auto text = said.dump();
    auto fingerprint = crypto::sha256_hex(text);
    come_to({LineKind::Content, fingerprint, {}, 0});
    // One that nothing names was written over since, and is kept as it is: what
    // names it later brings it again, and it is checked then.
    if (const auto asked = contents_asked_.find(fingerprint); asked != contents_asked_.end()) {
        for (const auto& [part, id] : asked->second) {
            check_value(id, part, said);
        }
        contents_asked_.erase(asked);
    }
    state_.contents.emplace(std::move(fingerprint), std::move(text));
}

void StateReader::read_media(const json& said)
{
    hold_to(said, {"path", "size", "root", "counter", "machine"});
    auto media = media_from_json(said);
    check_media_path(media.path);
    media.version = db::SyncVersion{counter_from(member(said, "counter")), text_of(member(said, "machine"))};
    check_here({media.version->machine, 1});
    come_to({LineKind::Media, media.path, {}, 0});
    auto path = media.path;
    state_.media.emplace(std::move(path), std::move(media));
}

ReplicatedState StateReader::finish()
{
    if (!contents_asked_.empty()) {
        refuse(contents_asked_.begin()->second.begin()->second, "names a content that is not there");
    }
    for (const auto& [id, record] : state_.records) {
        for (const auto& [machine, sequence] : record.last_creates) {
            check_touched(id, record, {machine, sequence});
        }
        const auto& values = state_.values.at(id);
        if (!values.empty() && record.touches.empty()) {
            refuse(id, "is written, and no file touched it");
        }
        for (const auto& [field, write] : values.fields) {
            check_touched(id, record, write.by.file);
        }
        for (const auto& [field, list] : values.words) {
            for (const auto& [word, marks] : list.words) {
                for (const auto& [machine, sequence] : marks.added) {
                    check_touched(id, record, {machine, sequence});
                }
            }
            if (list.order) {
                check_touched(id, record, list.order->by.file);
            }
        }
        if (db::is_the_librarys_uid(id.table, id.key)) {
            const auto value = values.fields.find("value");
            if (value != values.fields.end() ? value->second.value != label_.origin.library : record.exists()) {
                refuse(id, "gives the library another uid");
            }
        }
    }
    for (const auto& [id, deleted] : state_.deletes) {
        if (deleted.parts_here.empty()) {
            refuse("A delete with no part of it");
        }
    }
    return std::move(state_);
}

}  // namespace

SnapshotWriter::SnapshotWriter(Emit on_part, std::int64_t part_bytes)
    : emit_(std::move(on_part))
    , part_bytes_(part_bytes)
{
}

void SnapshotWriter::begin(LinePlace place)
{
    if (last_ && !(*last_ < place)) {
        throw std::logic_error("A snapshot is given out of its order at " + place.first + " " + place.second);
    }
    last_ = std::move(place);
}

void SnapshotWriter::add_context(const FileId& file, const FileCounts& seen)
{
    begin(place_of(LineKind::Context, file));
    json said{{"machine", file.machine}, {"sequence", file.sequence}};
    write_seen(said, seen, file);
    add_line(json{{"context", std::move(said)}}.dump());
}

void SnapshotWriter::add_record(const RecordId& id, const RecordState& record, const RecordValues& values)
{
    begin({LineKind::Record, id.table, id.key, 0});
    RecordLines lines(id, static_cast<std::size_t>(part_bytes_),
                      [this](json said) { add_line(json{{"record", std::move(said)}}.dump()); });
    if (!record.last_creates.empty()) {
        json created = json::object();
        for (const auto& [machine, last] : record.last_creates) {
            created[machine] = json::array({record.first_creates.at(machine), last});
        }
        const auto bytes = created.dump().size();
        lines.room_for(bytes)["created"] = std::move(created);
    }
    if (!record.touches.empty()) {
        json touched(record.touches);
        const auto bytes = touched.dump().size();
        lines.room_for(bytes)["touched"] = std::move(touched);
    }
    write_owners(lines, record);
    write_fields(lines, values);
    write_words(lines, values);
    lines.end();
}

void SnapshotWriter::add_delete(const FileId& id, const Delete& deleted)
{
    begin(place_of(LineKind::Delete, id));
    json said{{"machine", id.machine}, {"sequence", id.sequence}, {"parts", deleted.parts}};
    write_seen(said, deleted.seen, id);
    add_line(json{{"delete", std::move(said)}}.dump());
    for (const auto& [number, part] : deleted.parts_here) {
        json records = json::array();
        for (const auto& [record, ties] : part.records) {
            records.push_back(deleted_to_json(record, ties));
        }
        add_line(json{{"delete_part",
                       {{"machine", id.machine},
                        {"sequence", id.sequence},
                        {"part", number},
                        {"records", std::move(records)}}}}
                     .dump());
    }
}

void SnapshotWriter::add_content(std::string_view fingerprint, std::string_view text)
{
    begin({LineKind::Content, std::string(fingerprint), {}, 0});
    add_line(R"({"content":)" + std::string(text) + "}");
}

void SnapshotWriter::add_media(const db::MediaDigest& media)
{
    if (!media.version) {
        throw std::logic_error("A snapshot is given a media file with no version: " + media.path);
    }
    begin({LineKind::Media, media.path, {}, 0});
    auto said = media_to_json(media);
    said["counter"] = media.version->counter;
    said["machine"] = media.version->machine;
    add_line(json{{"media", std::move(said)}}.dump());
}

/// ``text``, a line of what ``last_`` is, in the part it falls in.
void SnapshotWriter::add_line(std::string_view text)
{
    constexpr auto most = k_snapshot_part_most / k_snapshot_part_bytes;
    const auto bytes = static_cast<std::int64_t>(text.size()) + 1;
    if (!part_.empty() && static_cast<std::int64_t>(part_.size()) + bytes > most * part_bytes_) {
        end_part();
    }
    part_.append(text).append("\n");
    // Whoever names records can have each line end a part: with a least size it
    // takes gigabytes to make more of them than an index names.
    if (last_ && static_cast<std::int64_t>(part_.size()) >= part_bytes_ / 4
        && part_ends_after(last_->first + '\x1f' + last_->second + '\x1f' + std::to_string(last_->sequence), bytes,
                        part_bytes_)) {
        end_part();
    }
}

void SnapshotWriter::end_part()
{
    if (part_.empty()) {
        return;
    }
    parts_.push_back({crypto::sha256_hex(part_), static_cast<std::int64_t>(part_.size())});
    emit_(parts_.back(), part_);
    part_.clear();
}

std::vector<SnapshotPartRef> SnapshotWriter::finish()
{
    end_part();
    return std::move(parts_);
}

ReplicatedState read_snapshot_state(const SnapshotLabel& label,
                                    const std::function<std::string(const SnapshotPartRef&)>& part,
                                    const HeldContent& held)
{
    if (label.format != k_snapshot_file_format || label.schema != db::k_schema_version) {
        throw std::logic_error("Only the label of a snapshot of another format or schema is read");
    }
    const auto name = snapshot_file_name(label.origin.library, label.name());
    StateReader reader(label, held);
    for (const auto& ref : label.parts) {
        const auto text = part(ref);
        if (crypto::sha256_hex(text) != ref.sha256) {
            throw DamagedFile("The part " + ref.sha256 + " of the snapshot " + name.name + " is damaged.");
        }
        refusing(name, [&] {
            if (static_cast<std::int64_t>(text.size()) != ref.size) {
                refuse("A part is not of the size it says");
            }
            reader.read_part(text);
        });
    }
    return refusing(name, [&] { return reader.finish(); });
}

}  // namespace seventhslide::sync
