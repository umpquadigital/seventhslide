#include "seventhslide/sync/snapshot_file.hpp"

#include "checked_json.hpp"
#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "signed_body.hpp"

#include <nlohmann/json.hpp>

#include <set>
#include <stdexcept>
#include <utility>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

/// The first 64 bits of the SHA-256 of ``name``.
std::uint64_t name_hash(std::string_view name)
{
    const auto digest = crypto::sha256(name);
    std::uint64_t u = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        u = (u << 8) | static_cast<unsigned char>(digest[i]);
    }
    return u;
}

/// 2^64 / ``target``, rounded down: (2^64 - ``target``) / ``target`` + 1.
std::uint64_t per_byte(std::uint64_t target)
{
    return (UINT64_MAX - (target - 1)) / target + 1;
}

/// Whether an index of a snapshot that holds ``files`` may say how many of
/// ``other``'s files those of ``writer`` were made with. Of a computer none of
/// whose files it holds it does not: files may name any number of those, and
/// no index could hold them.
bool names_in_built_on(const FileCounts& files, const std::string& writer, const std::string& other)
{
    return other != writer && files.contains(other);
}

std::int64_t count_all(const std::map<std::string, WriterFiles>& files)
{
    FileCounts counts;
    for (const auto& [machine, writer] : files) {
        counts.emplace(machine, writer.count);
    }
    return files_counted(counts);
}

Stamp stamp_from_json(const json& entry)
{
    Stamp out{text_of(member(entry, "digest")), text_of(member(entry, "signature"))};
    const auto signature = crypto::from_base64(out.signature);
    if (!is_fingerprint(out.digest) || !signature || signature->size() != crypto::PublicKey::k_signature_size) {
        refuse("No stamp of a file: " + seventhslide::json::brief(entry));
    }
    return out;
}

/// ``later``: of an index of a later format or schema, whose entries may hold
/// more.
std::map<std::string, WriterFiles> files_from_json(const json& entries, bool later)
{
    if (entries.size() > k_most_computers) {
        refuse("It holds the files of more computers than a library has");
    }
    FileCounts counts;
    for (const auto& [machine, entry] : entries.items()) {
        if (!is_machine_id(machine)) {
            refuse("No computer: " + seventhslide::json::brief(json(machine)));
        }
        if (!entry.is_object()) {
            refuse("Not what it holds of a computer's files: " + seventhslide::json::brief(entry));
        }
        counts.emplace(machine, number_in(entry, "count", 1, k_max_sequence));
    }
    std::map<std::string, WriterFiles> out;
    for (const auto& [machine, entry] : entries.items()) {
        if (!later) {
            hold_to(entry, {"count", "digest", "signature", "built_on"});
        }
        WriterFiles writer{counts.at(machine), stamp_from_json(entry), {}};
        if (const auto* built_on = held(entry, "built_on", json::value_t::object)) {
            writer.built_on = counts_from_json(*built_on);
        }
        for (const auto& [other, count] : writer.built_on) {
            if (!names_in_built_on(counts, machine, other)) {
                refuse("It says files were made with their own writer's, or a computer's it holds none of: "
                       + seventhslide::json::brief(json(other)));
            }
        }
        out.emplace(machine, std::move(writer));
    }
    return out;
}

std::vector<SnapshotPartRef> parts_from_json(const json& entries, bool later)
{
    if (entries.size() > k_most_snapshot_parts) {
        refuse("It has more parts than a snapshot has");
    }
    std::vector<SnapshotPartRef> out;
    std::set<std::string> named;
    for (const auto& entry : entries) {
        if (!entry.is_object()) {
            refuse("Not a part: " + seventhslide::json::brief(entry));
        }
        if (!later) {
            hold_to(entry, {"sha256", "size"});
        }
        SnapshotPartRef part{text_of(member(entry, "sha256")), number_in(entry, "size", 1, k_largest_store_file + 1)};
        if (!is_part_name(part.sha256)) {
            refuse("No name of a part: " + seventhslide::json::brief(json(part.sha256)));
        }
        if (!named.insert(part.sha256).second) {
            refuse("A part named twice: " + part.sha256);
        }
        out.push_back(std::move(part));
    }
    return out;
}

/// The label ``body`` is, which must be that of ``name`` of ``library``.
SnapshotLabel label_from_json(const json& body, std::string_view library, const SnapshotName& name)
{
    if (!body.is_object()) {
        refuse("It is no snapshot's index");
    }
    auto head = head_from_json(body, library, k_snapshot_file_format);
    SnapshotLabel out;
    out.format = head.format;
    out.schema = head.schema;
    out.origin = std::move(head.origin);
    if (!head.later) {
        hold_to(body, {"format", "schema", "library", "computer", "time", "machine", "counter", "files", "parts"});
    }
    out.machine = text_of(member(body, "machine"));
    if (const auto* files = held(body, "files", json::value_t::object)) {
        out.files = files_from_json(*files, head.later);
    }
    if (out.name() != name) {
        refuse("It says it is another file");
    }
    if (out.files.empty() || !is_machine_id(out.machine)) {
        refuse("It holds no files, or names no computer");
    }
    out.counter = number_in(body, "counter", 1, most_counter(name.files) + 1);
    if (const auto* parts = held(body, "parts", json::value_t::array)) {
        out.parts = parts_from_json(*parts, head.later);
    }
    return out;
}

json to_json(const SnapshotLabel& label)
{
    auto out = head_to_json(k_snapshot_file_format, label.origin);
    out["machine"] = label.machine;
    out["counter"] = label.counter;
    for (const auto& [machine, writer] : label.files) {
        auto& entry = out["files"][machine];
        entry = {{"count", writer.count}, {"digest", writer.stamp.digest}, {"signature", writer.stamp.signature}};
        if (!writer.built_on.empty()) {
            entry["built_on"] = writer.built_on;
        }
    }
    for (const auto& part : label.parts) {
        out["parts"].push_back({{"sha256", part.sha256}, {"size", part.size}});
    }
    return out;
}

}  // namespace

SnapshotName SnapshotLabel::name() const
{
    return {machine, count_all(files)};
}

bool part_ends_after(std::string_view name, std::int64_t bytes, std::int64_t target)
{
    if (target < 2) {
        throw std::invalid_argument("A part's size is 2 bytes at least");
    }
    if (bytes >= target) {
        return true;
    }
    return name_hash(name) < static_cast<std::uint64_t>(bytes) * per_byte(static_cast<std::uint64_t>(target));
}

std::map<std::string, WriterFiles> files_in(const ReplicatedState& state, const Stamps& stamps)
{
    std::map<std::string, WriterFiles> out;
    for (const auto& [machine, count] : state.absorbed) {
        WriterFiles writer{count, stamps.at({machine, count}), {}};
        for (const auto& [other, most] : state.built_on.at(machine)) {
            if (names_in_built_on(state.absorbed, machine, other)) {
                writer.built_on.emplace(other, most);
            }
        }
        out.emplace(machine, std::move(writer));
    }
    return out;
}

FileName snapshot_file_name(std::string_view library, const SnapshotName& name)
{
    return {"snapshot", std::string(library) + "/" + name.machine + "/" + std::to_string(name.files)};
}

std::string write_snapshot_index(const SnapshotLabel& label, const crypto::SigningKey& key)
{
    const auto file = snapshot_file_name(label.origin.library, label.name());
    auto text = sign_body(file, [&] { return to_json(label).dump(); }, key);
    if (read_snapshot_index(label.origin.library, label.name(), key.public_key(), text) != label) {
        refuse_file(file, "It would not be read as it was written");
    }
    return text;
}

SnapshotLabel read_snapshot_index(std::string_view library, const SnapshotName& name, const crypto::PublicKey& key,
                                  std::string_view text)
{
    const auto file = snapshot_file_name(library, name);
    const auto read = read_signed_by(key, file, text);
    return refusing(file, [&] { return label_from_json(parse_body(read.body), library, name); });
}

}  // namespace seventhslide::sync
