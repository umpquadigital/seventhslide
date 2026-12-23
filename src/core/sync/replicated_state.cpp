#include "seventhslide/sync/replicated_state.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace seventhslide::sync {

namespace {

void join_greatest(FileCounts& into, const FileCounts& other)
{
    for (const auto& [machine, count] : other) {
        auto& mine = into.try_emplace(machine, count).first->second;
        mine = std::max(mine, count);
    }
}

void join_least(FileCounts& into, const FileCounts& other)
{
    for (const auto& [machine, count] : other) {
        auto& mine = into.try_emplace(machine, count).first->second;
        mine = std::min(mine, count);
    }
}

/// The later of two writes to one place, by that place's key.
template <typename Write>
void join_latest(std::map<std::string, Write>& into, const std::map<std::string, Write>& other)
{
    for (const auto& [key, write] : other) {
        auto& mine = into.try_emplace(key, write).first->second;
        if (mine.by < write.by) {
            mine = write;
        }
    }
}

void join_words(WordList& into, const WordList& other)
{
    for (const auto& [word, marks] : other.words) {
        auto& mine = into.words[word];
        join_greatest(mine.added, marks.added);
        join_greatest(mine.removed, marks.removed);
    }
    if (other.order && (!into.order || into.order->by < other.order->by)) {
        into.order = other.order;
    }
}

void join_record(RecordState& into, const RecordState& other)
{
    join_least(into.first_creates, other.first_creates);
    join_greatest(into.last_creates, other.last_creates);
    join_greatest(into.touches, other.touches);
    for (const auto& [field, writes] : other.owners) {
        join_latest(into.owners[field], writes);
    }
    into.deleted_by.insert(other.deleted_by.begin(), other.deleted_by.end());
}

void join_values(RecordValues& into, const RecordValues& other)
{
    join_latest(into.fields, other.fields);
    for (const auto& [field, list] : other.words) {
        join_words(into.words[field], list);
    }
}

/// A name means the same bytes for good, so two declarations differ only in
/// their versions, and the first made stands. Should they differ in more, the
/// same one still stands everywhere.
void join_media(db::MediaDigest& into, const db::MediaDigest& other)
{
    const auto order = [](const db::MediaDigest& m) { return std::tie(m.version, m.size, m.root); };
    if (order(other) < order(into)) {
        into = other;
    }
}

}  // namespace

std::int64_t count_of(const FileCounts& counts, const std::string& machine)
{
    const auto it = counts.find(machine);
    return it == counts.end() ? 0 : it->second;
}

bool saw(const FileCounts& counts, const FileId& file)
{
    return file.sequence <= count_of(counts, file.machine);
}

bool WordMarks::present() const
{
    return std::ranges::any_of(added, [this](const auto& add) { return add.second > count_of(removed, add.first); });
}

bool Delete::complete() const
{
    return parts_here.size() == static_cast<std::size_t>(parts);
}

const DeletePart* Delete::part_of(const RecordId& record) const
{
    for (const auto& [number, part] : parts_here) {
        if (part.records.contains(record)) {
            return &part;
        }
    }
    return nullptr;
}

void join(ReplicatedState& into, const ReplicatedState& other)
{
    const auto not_read = [&into](const RecordId& id) { return into.records.contains(id) && !into.values.contains(id); };
    for (const auto& [id, values] : other.values) {
        if (!values.empty() && not_read(id)) {
            throw std::logic_error("A record is joined whose values were not read: " + id.table + " " + id.key);
        }
    }
    join_greatest(into.absorbed, other.absorbed);
    into.greatest_counter = std::max(into.greatest_counter, other.greatest_counter);
    // A file's context, and a content by its fingerprint, are the same
    // wherever they are.
    into.contexts.insert(other.contexts.begin(), other.contexts.end());
    into.contents.insert(other.contents.begin(), other.contents.end());
    for (const auto& [machine, counts] : other.built_on) {
        join_greatest(into.built_on[machine], counts);
    }
    for (const auto& [id, values] : other.values) {
        if (!not_read(id)) {
            join_values(into.values[id], values);
        }
    }
    for (const auto& [id, record] : other.records) {
        join_record(into.records[id], record);
    }
    for (const auto& [id, deleted] : other.deletes) {
        // A delete never changes: only more of its parts come.
        auto& mine = into.deletes.try_emplace(id, deleted).first->second;
        mine.parts_here.insert(deleted.parts_here.begin(), deleted.parts_here.end());
    }
    for (const auto& [path, digest] : other.media) {
        join_media(into.media.try_emplace(path, digest).first->second, digest);
    }
}

}  // namespace seventhslide::sync
