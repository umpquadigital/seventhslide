#include "seventhslide/sync/file_changes.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/db/sync_tables.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace seventhslide::sync {

namespace {

bool is_part(std::string_view table, std::string_view field)
{
    return std::ranges::any_of(db::parts_of(table), [field](const db::SyncPart& p) { return p.table == field; });
}

/// The words ``changes`` changes, into ``list``.
void add_words(WordList& list, const WordChanges& changes, const WrittenBy& by)
{
    for (const auto& word : changes.added) {
        list.words[word].added[by.file.machine] = by.file.sequence;
    }
    for (const auto& [word, adds] : changes.removed) {
        list.words[word].removed = adds;
    }
    if (changes.order) {
        list.order = WordOrder{*changes.order, by};
    }
}

/// What ``counts`` says of the other computers, and ``file`` of its own.
FileCounts with_file(FileCounts counts, const FileId& file)
{
    counts[file.machine] = file.sequence;
    return counts;
}

}  // namespace

ReplicatedState changes_of(const FileChanges& changes)
{
    const auto& [machine, sequence] = changes.file;
    const WrittenBy by{changes.counter, changes.file};
    ReplicatedState out;
    out.absorbed[machine] = sequence;
    out.greatest_counter = changes.counter;
    out.built_on[machine] = changes.seen;

    bool keeps_context = changes.deleted.has_value();
    for (const auto& [id, change] : changes.records) {
        auto& record = out.records[id];
        auto& values = out.values[id];
        bool touched = change.created || change.touched || !change.words.empty();
        for (const auto& [field, write] : change.fields) {
            touched = touched || !write.cut;
            keeps_context = keeps_context || db::keeps_both(id.table, field);
            if (const auto* ref = db::column_reference(id.table, field); ref != nullptr && ref->owner) {
                record.owners[field][machine] = {write.value, by};
                keeps_context = true;
            } else if (is_part(id.table, field)) {
                auto content = write.value.dump();
                auto fingerprint = crypto::sha256_hex(content);
                values.fields[field] = {fingerprint, by};
                out.contents.emplace(std::move(fingerprint), std::move(content));
            } else {
                values.fields[field] = {write.value, by};
            }
        }
        for (const auto& [field, words] : change.words) {
            add_words(values.words[field], words, by);
        }
        if (change.created) {
            record.first_creates[machine] = sequence;
            record.last_creates[machine] = sequence;
            keeps_context = true;
            // An entry's owner is in its key: written by whatever creates it.
            for (const auto& ref : db::owner_references(id.table)) {
                if (const auto owner = db::key_column_value(id.table, id.key, ref.field); !owner.empty()) {
                    record.owners[std::string(ref.field)][machine] = {owner, by};
                }
            }
        }
        if (touched) {
            record.touches[machine] = sequence;
        }
    }
    if (const auto& deleted = changes.deleted) {
        out.deletes[deleted->first] = {with_file(deleted->seen, deleted->first),
                                       deleted->parts,
                                       {{deleted->part, {changes.file, deleted->records}}}};
        for (const auto& [id, ties] : deleted->records) {
            out.records[id].deleted_by.emplace(deleted->first, deleted->part);
            out.values.try_emplace(id);
        }
    }
    if (keeps_context) {
        out.contexts[changes.file] = with_file(changes.seen, changes.file);
    }
    for (auto digest : changes.media) {
        digest.version = db::SyncVersion{changes.counter, machine};
        out.media.insert_or_assign(digest.path, std::move(digest));
    }
    return out;
}

}  // namespace seventhslide::sync
