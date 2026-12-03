// An edition: made from the library, and read back (see the header).

#include "seventhslide/signage/edition.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/db/config_repository.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/signage_repository.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/app_settings.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/live_source.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/signage/needs.hpp"
#include "seventhslide/sync/media_pieces.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/sync_store.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <system_error>
#include <utility>

namespace seventhslide::signage {
namespace {

using nlohmann::json;
namespace jr = seventhslide::json;

/// How deep a part may nest: an entry's document, within it.
constexpr int k_part_depth = jr::k_max_depth + 8;

/// Throws, naming what is wrong with an edition received.
[[noreturn]] void malformed(const std::string& what)
{
    throw std::runtime_error("Not an edition: " + what);
}

[[nodiscard]] bool is_hex(std::string_view s, std::size_t length)
{
    return s.size() == length
           && std::ranges::all_of(s, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] const json& member(const json& j, const char* key)
{
    const auto found = j.find(key);
    if (found == j.end()) {
        malformed(std::string("no ") + key);
    }
    return *found;
}

[[nodiscard]] std::string text(const json& j, const char* key)
{
    const auto& v = member(j, key);
    if (!v.is_string()) {
        malformed(std::string(key) + " is not text");
    }
    return v.get<std::string>();
}

[[nodiscard]] std::int64_t number(const json& j, const char* key)
{
    const auto& v = member(j, key);
    if (!v.is_number_integer()) {
        malformed(std::string(key) + " is not a whole number");
    }
    return v.get<std::int64_t>();
}

// --- the program, as an edition holds it -----------------------------------

[[nodiscard]] json program_value(const model::SignageProgram& p, const std::string& ccli)
{
    json stacks = json::array();
    for (const auto& s : p.stacks) {
        stacks.push_back(s.to_json());
    }
    json loops = json::object();
    for (const auto& [id, on] : p.stack_loops) {
        loops[id] = on;
    }
    // Which strips this computer listens to is its own.
    auto mix = p.mix;
    for (auto* strips : {&mix.stacks, &mix.outputs}) {
        for (auto& [id, strip] : *strips) {
            strip.listen = false;
        }
    }
    return {{"uid", p.uid},
            {"name", p.name},
            {"time_zone", p.time_zone},
            {"stacks", std::move(stacks)},
            {"stack_type_defaults", p.stack_type_defaults.to_json()},
            {"stack_loops", std::move(loops)},
            {"theme_priority", p.theme_priority},
            {"mix", mix.to_json()},
            {"ccli_licence", ccli}};
}

void read_program_value(const json& v, EditionContent& out)
{
    if (!v.is_object()) {
        malformed("the program is not an object");
    }
    auto& p = out.program;
    p.uid = text(v, "uid");
    p.name = text(v, "name");
    p.time_zone = text(v, "time_zone");
    std::vector<model::StackDef> stacks;
    for (const auto& s : jr::array_or_empty(v, "stacks")) {
        stacks.push_back(model::StackDef::from_json(s));
    }
    p.stacks = model::normalize_stacks(std::move(stacks));
    p.stack_type_defaults = model::StackTypeDefaults::from_json(jr::object_or_empty(v, "stack_type_defaults"));
    const auto loops = jr::object_or_empty(v, "stack_loops");
    for (const auto& [id, on] : loops.items()) {
        if (on.is_boolean()) {
            p.stack_loops[id] = on.get<bool>();
        }
    }
    p.theme_priority = model::normalize_theme_priority(jr::strings_or_empty(v, "theme_priority"));
    p.mix = library::LibraryMix::from_json(jr::object_or_empty(v, "mix"));
    out.ccli_licence = jr::str_or(v, "ccli_licence");
}

[[nodiscard]] json entry_value(const model::SignageEntry& e)
{
    return {{"item_type", e.item_type},
            {"data", e.data},
            {"starts_at", e.starts_at},
            {"ends_at", e.ends_at},
            {"speed_ms", e.speed_ms}};
}

[[nodiscard]] json font_value(const EditionFont& f)
{
    return {{"family", f.family}, {"bold", f.bold}, {"italic", f.italic}, {"variable", f.variable}};
}

/// The order an edition's entries are in, and what each kind is called.
enum Kind { Program, Output, Entry, Destination, Source, Font };

[[nodiscard]] const char* kind_name(Kind kind)
{
    switch (kind) {
    case Program:
        return "program";
    case Output:
        return "output";
    case Entry:
        return "entry";
    case Destination:
        return "destination";
    case Source:
        return "source";
    case Font:
        return "font";
    }
    return "";
}

/// An entry's name: its kind, and what it is of ("output/<uid>").
[[nodiscard]] std::string entry_name(Kind kind, std::string_view of)
{
    return of.empty() ? std::string(kind_name(kind)) : std::string(kind_name(kind)) + "/" + std::string(of);
}

/// Writes an edition's parts, an entry at a time.
class Parts {
public:
    /// A part ends near ``target`` bytes on average, and is never more than
    /// four times that but for an entry that large, alone.
    Parts(Edition& out, std::int64_t target) : out_(out), target_(target), most_(4 * target) {}

    void add(Kind kind, std::string_view of, const json& value)
    {
        const auto name = entry_name(kind, of);
        auto text = json{{"name", name}, {"value", value}}.dump();
        if (text.size() > db::k_largest_record) {
            throw sync::EntryTooLarge("A program's " + std::string(kind_name(kind))
                                          + " is too large to send to a signage machine",
                                      static_cast<std::int64_t>(text.size()));
        }
        if (!part_.empty() && static_cast<std::int64_t>(part_.size() + text.size()) + 4 > most_) {
            cut();
        }
        if (!part_.empty()) {
            part_ += ',';
        } else {
            part_ = R"({"edition":)" + std::to_string(k_edition_format) + R"(,"entries":[)";
        }
        part_ += text;
        if (sync::part_ends_after(name, static_cast<std::int64_t>(text.size()), target_)) {
            cut();
        }
    }

    void finish() { cut(); }

private:
    void cut()
    {
        if (part_.empty()) {
            return;
        }
        part_ += "]}";
        auto sha = crypto::sha256_hex(part_);
        out_.index.parts.push_back({sha, static_cast<std::int64_t>(part_.size())});
        out_.parts.emplace(std::move(sha), std::move(part_));
        part_.clear();
    }

    Edition& out_;
    std::int64_t target_;
    std::int64_t most_;
    std::string part_;
};

}  // namespace

// --- the index ------------------------------------------------------------------

json edition_index_to_json(const EditionIndex& index)
{
    json parts = json::array();
    for (const auto& p : index.parts) {
        parts.push_back({{"sha256", p.sha256}, {"size", p.size}});
    }
    json files = json::array();
    for (const auto& f : index.files) {
        files.push_back({{"path", f.path}, {"size", f.size}, {"root", f.root}});
    }
    return {{"edition", index.format},
            {"schema", index.schema},
            {"library", index.library},
            {"program", index.program},
            {"machine", index.machine},
            {"parts", std::move(parts)},
            {"files", std::move(files)}};
}

EditionIndex edition_index_from_json(const json& j)
{
    if (!j.is_object()) {
        malformed("not an object");
    }
    EditionIndex out;
    const auto format = number(j, "edition");
    const auto schema = number(j, "schema");
    if (format > std::numeric_limits<int>::max() || schema > std::numeric_limits<int>::max()) {
        malformed("a format or schema that is not one");
    }
    out.format = static_cast<int>(format);
    out.schema = static_cast<int>(schema);
    if (out.format != k_edition_format) {
        throw EditionUnreadable(out.format > k_edition_format
                                    ? "It was sent by a newer SeventhSlide, which this machine cannot read."
                                    : "It was sent by an older SeventhSlide, which this machine cannot read.");
    }
    if (out.schema != db::k_schema_version) {
        throw EditionUnreadable(out.schema > db::k_schema_version
                                    ? "Its library is of a newer SeventhSlide than this machine runs."
                                    : "Its library is of an older SeventhSlide than this machine runs.");
    }
    out.library = text(j, "library");
    out.program = text(j, "program");
    out.machine = text(j, "machine");
    if (!is_hex(out.library, 32) || !is_hex(out.program, 32) || !sync::is_machine_id(out.machine)) {
        malformed("a library, program or machine that is not one");
    }
    const auto& parts = member(j, "parts");
    const auto& files = member(j, "files");
    if (!parts.is_array() || !files.is_array() || parts.size() > k_most_edition_parts
        || files.size() > k_most_edition_files) {
        malformed("parts or files that are not a list, or too many");
    }
    std::set<std::string> named;
    for (const auto& p : parts) {
        sync::SnapshotPartRef ref{text(p, "sha256"), number(p, "size")};
        if (!sync::is_part_name(ref.sha256) || ref.size <= 0
            || ref.size > static_cast<std::int64_t>(sync::k_largest_store_file) || !named.insert(ref.sha256).second) {
            malformed("a part that is not one, or named twice");
        }
        out.parts.push_back(std::move(ref));
    }
    std::set<std::string> paths;
    for (const auto& f : files) {
        db::MediaDigest d;
        d.path = text(f, "path");
        d.size = number(f, "size");
        d.root = text(f, "root");
        if (!db::is_sync_media_path(d.path) || d.size < 0 || d.size > k_largest_edition_file || !is_hex(d.root, 64)
            || !paths.insert(d.path).second) {
            malformed("a file that is not one, or named twice");
        }
        out.files.push_back(std::move(d));
    }
    return out;
}

json edition_to_json(const Edition& edition)
{
    json parts = json::array();
    for (const auto& ref : edition.index.parts) {
        parts.push_back(edition.parts.at(ref.sha256));
    }
    return {{"index", edition_index_to_json(edition.index)}, {"parts", std::move(parts)}};
}

Edition edition_from_json(const json& j)
{
    if (!j.is_object() || !j.contains("index") || !j.contains("parts") || !j["parts"].is_array()) {
        throw std::runtime_error("A sent program is not one.");
    }
    Edition out;
    out.index = edition_index_from_json(j["index"]);
    const auto& parts = j["parts"];
    if (parts.size() != out.index.parts.size()) {
        throw std::runtime_error("A sent program has another number of parts than its index names.");
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& ref = out.index.parts[i];
        if (!parts[i].is_string()) {
            throw std::runtime_error("A sent program's part is not text.");
        }
        auto text = parts[i].get<std::string>();
        if (static_cast<std::int64_t>(text.size()) != ref.size || crypto::sha256_hex(text) != ref.sha256) {
            throw std::runtime_error("A sent program's part is not what its index names.");
        }
        out.parts.emplace(ref.sha256, std::move(text));
    }
    out.hash = edition_hash(out.index);
    return out;
}

std::string edition_hash(const EditionIndex& index)
{
    return crypto::sha256_hex(edition_index_to_json(index).dump());
}

// --- made from the library ------------------------------------------------------

std::optional<EditionContent> read_edition_content(db::Database& db, std::int64_t program_id,
                                                   std::string_view machine)
{
    // As one moment: the window may write meanwhile.
    const db::ReadTransaction read(db);
    db::SignageRepository repo(db);
    auto program = repo.get_program(program_id);
    if (!program) {
        return std::nullopt;
    }
    EditionContent out;
    out.destinations = repo.load_destinations(program_id, machine);
    // The sources set for the live sources its entries name: one set for a
    // source no entry names any more is left here.
    std::set<std::string> named;
    for (const auto& e : program->entries) {
        if (e.item_type == model::k_item_type_live) {
            named.insert(model::live_source_key(model::live_source_from_item_data(e.data)));
        }
    }
    for (auto& [key, data] : repo.load_sources(program_id, machine)) {
        if (named.contains(key)) {
            out.sources.emplace(key, std::move(data));
        }
    }
    if (const auto ccli = db::ConfigRepository(db).get_setting(model::k_setting_ccli_licence);
        ccli && ccli->is_string()) {
        out.ccli_licence = ccli->get<std::string>();
    }
    // The families its themes and its entries name, and the library's faces
    // of them that text shows.
    std::set<std::string> families;
    for (const auto& oc : program->outputs) {
        for (const auto& f : db::font_families_named_in(oc.to_persist_dict())) {
            families.insert(util::to_lower(f));
        }
    }
    for (const auto& e : program->entries) {
        for (const auto& f : needs_of(e.item_type, e.data).families) {
            families.insert(util::to_lower(f));
        }
    }
    for (const auto& face : db::FontRepository(db).list_faces()) {
        if (families.contains(util::to_lower(face.family)) && db::is_media_file_name(face.filename)) {
            out.fonts.push_back({face.family, face.bold, face.italic, face.variable, face.filename});
        }
    }
    std::ranges::sort(out.fonts, {}, &EditionFont::filename);
    out.program = std::move(*program);
    return out;
}

std::set<std::string> edition_files(const EditionContent& content)
{
    std::set<std::string> out;
    for (const auto& oc : content.program.outputs) {
        for (auto& path : db::files_owned("signage_outputs", oc.id, oc.to_persist_dict())) {
            out.insert(std::move(path));
        }
    }
    for (const auto& e : content.program.entries) {
        const auto needs = needs_of(e.item_type, e.data);
        out.insert(needs.files.begin(), needs.files.end());
    }
    for (const auto& f : content.fonts) {
        out.insert(std::string(model::k_fonts_subdir) + "/" + f.filename);
    }
    return out;
}

DigestOf digests_in(std::filesystem::path media, std::filesystem::path pieces)
{
    return [media = std::move(media), hashes = sync::PieceHashes(std::move(pieces))](
               const std::string& path) -> std::optional<db::MediaDigest> {
        std::error_code ec;
        const auto file = media / path;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec) {
            return std::nullopt;
        }
        const auto of = hashes.of(path, file);
        if (!of) {
            return std::nullopt;
        }
        return db::MediaDigest{path, static_cast<std::int64_t>(size), sync::media_root(*of), std::nullopt};
    };
}

Edition make_edition(const EditionContent& content,
                     const std::string& library,
                     const std::string& machine,
                     const DigestOf& digest_of,
                     std::int64_t part_bytes)
{
    const auto& p = content.program;
    if (p.uid.empty()) {
        throw std::invalid_argument("A program that is not stored has no edition");
    }
    Edition out;
    out.index.schema = db::k_schema_version;
    out.index.library = library;
    out.index.program = p.uid;
    out.index.machine = machine;
    Parts parts(out, part_bytes);
    parts.add(Program, {}, program_value(p, content.ccli_licence));
    for (const auto& oc : p.outputs) {
        parts.add(Output, oc.id, oc.to_persist_dict());
    }
    for (const auto& e : p.entries) {
        parts.add(Entry, e.uid, entry_value(e));
    }
    for (const auto& oc : p.outputs) {
        if (const auto it = content.destinations.find(oc.id); it != content.destinations.end()) {
            parts.add(Destination, oc.id, it->second);
        }
    }
    for (const auto& [key, data] : content.sources) {
        parts.add(Source, key, data);
    }
    for (const auto& f : content.fonts) {
        parts.add(Font, f.filename, font_value(f));
    }
    parts.finish();
    for (const auto& path : edition_files(content)) {
        if (auto digest = digest_of(path)) {
            digest->path = path;
            digest->version.reset();
            out.index.files.push_back(std::move(*digest));
        } else {
            out.missing.push_back(path);
        }
    }
    if (out.index.files.size() > k_most_edition_files) {
        throw std::invalid_argument("The program uses more files than a signage machine can be sent at once ("
                                    + std::to_string(k_most_edition_files) + " at most)");
    }
    if (out.index.parts.size() > k_most_edition_parts) {
        throw std::invalid_argument("The program is too large to send to a signage machine");
    }
    out.hash = edition_hash(out.index);
    return out;
}

// --- read back ---------------------------------------------------------------------

EditionContent read_edition(const EditionIndex& index,
                            const std::function<std::string(const std::string& sha256)>& part)
{
    EditionContent out;
    bool program = false;
    std::set<std::string> outputs;
    std::set<std::string> entries;
    std::set<std::string> fonts;
    // Each kind after the one before it, as they were written.
    int last = Program;
    for (const auto& ref : index.parts) {
        const auto bytes = part(ref.sha256);
        if (static_cast<std::int64_t>(bytes.size()) != ref.size || crypto::sha256_hex(bytes) != ref.sha256) {
            throw std::runtime_error("An edition's part is not the one its index names");
        }
        const auto j = seventhslide::json::parse_limited(bytes, k_part_depth).value_or(json());
        if (!j.is_object() || jr::int_or(j, "edition", 0) != k_edition_format) {
            malformed("a part that is not one");
        }
        for (const auto& e : member(j, "entries")) {
            const auto name = text(e, "name");
            const auto& value = member(e, "value");
            const auto slash = name.find('/');
            const auto kind_text = name.substr(0, slash);
            const auto of = slash == std::string::npos ? std::string() : name.substr(slash + 1);
            int kind = -1;
            for (const auto k : {Program, Output, Entry, Destination, Source, Font}) {
                if (kind_text == kind_name(k)) {
                    kind = k;
                }
            }
            if (kind < last || (kind == Program) == program) {
                malformed("entries out of order");
            }
            last = kind;
            switch (kind) {
            case Program:
                read_program_value(value, out);
                program = true;
                break;
            case Output: {
                if (!model::is_program_output_id(of) || !outputs.insert(of).second) {
                    malformed("an output that is not one");
                }
                auto oc = model::OutputConfig::from_dict(value);
                oc.id = of;
                out.program.outputs.push_back(std::move(oc));
                break;
            }
            case Entry: {
                if (!is_hex(of, 32) || !entries.insert(of).second) {
                    malformed("an entry that is not one, or given twice");
                }
                model::SignageEntry entry;
                entry.uid = of;
                entry.id = entry_id_of(of);
                entry.item_type = text(value, "item_type");
                entry.data = jr::object_or_empty(value, "data");
                entry.starts_at = jr::str_or(value, "starts_at");
                entry.ends_at = jr::str_or(value, "ends_at");
                entry.speed_ms = std::max<std::int64_t>(0, number(value, "speed_ms"));
                out.program.entries.push_back(std::move(entry));
                break;
            }
            case Destination:
                if (!outputs.contains(of) || !value.is_array() || out.destinations.contains(of)) {
                    malformed("destinations of no output, or given twice");
                }
                out.destinations[of] = value;
                break;
            case Source:
                if (of.empty() || !value.is_object() || out.sources.contains(of)) {
                    malformed("a source that is not one, or given twice");
                }
                out.sources[of] = value;
                break;
            case Font:
                if (!db::is_media_file_name(of) || !fonts.insert(of).second) {
                    malformed("a font that is not one, or given twice");
                }
                out.fonts.push_back({text(value, "family"), jr::bool_or(value, "bold", false),
                                     jr::bool_or(value, "italic", false), jr::bool_or(value, "variable", false),
                                     of});
                break;
            default:
                malformed("an entry of no kind it has");
            }
        }
    }
    if (!program) {
        malformed("no program");
    }
    if (out.program.uid != index.program) {
        malformed("another program than its index names");
    }
    return out;
}

std::int64_t entry_id_of(std::string_view uid)
{
    // The first 60 bits of the uid: positive, and as unlikely to be another
    // entry's as two uids are to begin alike.
    std::int64_t id = 0;
    const auto head = uid.substr(0, std::min<std::size_t>(uid.size(), 15));
    std::from_chars(head.data(), head.data() + head.size(), id, 16);
    return id > 0 ? id : 1;
}

}  // namespace seventhslide::signage
