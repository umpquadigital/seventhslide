#include "seventhslide/library/library.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/file_copy.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/random_id.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <string>
#include <system_error>
#include <utility>

namespace seventhslide::library {
namespace {

namespace fs = std::filesystem;

constexpr int k_registry_version = 1;

/// What a staging name starts and ends with.
constexpr std::string_view k_staging_prefix = ".import-";
constexpr std::string_view k_staging_suffix = ".part";

/// What ids for a library called ``name`` start from: its slug, or
/// "library" when nothing of it is left.
[[nodiscard]] std::string id_slug(std::string_view name)
{
    auto slug = slugify(name);
    return slug.empty() ? std::string{"library"} : slug;
}

/// The ``n``th id to try for ``slug`` (from 1): ``slug``, ``slug-2``, ...
[[nodiscard]] std::string nth_id(const std::string& slug, int n)
{
    return n == 1 ? slug : slug + "-" + std::to_string(n);
}

[[nodiscard]] fs::path normalized(const fs::path& p)
{
    std::error_code ec;
    auto abs = fs::weakly_canonical(p, ec);
    if (ec || abs.empty()) {
        abs = p.lexically_normal();
    }
    return abs;
}

}  // namespace

fs::path database_file(const fs::path& root)
{
    return root / std::string{k_database_filename};
}

fs::path media_root(const fs::path& root)
{
    return root / std::string{k_media_dirname};
}

fs::path sync_root(const fs::path& root)
{
    return root / std::string{k_sync_dirname};
}

fs::path staging_path(const fs::path& dir)
{
    return dir / (std::string(k_staging_prefix) + util::random_hex_id(2) + std::string(k_staging_suffix));
}

bool is_staging_name(std::string_view name) noexcept
{
    return name.size() > k_staging_prefix.size() + k_staging_suffix.size() && name.starts_with(k_staging_prefix)
           && name.ends_with(k_staging_suffix);
}

bool is_local_only(const fs::path& relative)
{
    const auto path = relative.lexically_normal();
    const auto leaf = path.filename().string();
    // Anywhere: a write's temp file, a file an import is still copying.
    if (leaf.ends_with(".tmp") || is_staging_name(leaf)) {
        return true;
    }
    auto part = path.begin();
    if (part == path.end()) {
        return false;
    }
    const auto first = part->string();
    if (first == k_sync_dirname) {
        return true;
    }
    if (++part == path.end()) {
        // At the root, beside the database.
        const std::string db(k_database_filename);
        return first == db + "-wal" || first == db + "-shm" || first == db + "-journal";
    }
    return first == k_media_dirname && part->string() == k_thumbs_dirname;
}

bool link_or_copy(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    if (!fs::is_symlink(from, ec)) {
        fs::create_hard_link(from, to, ec);
        if (!ec) {
            return true;
        }
    }
    const auto staging = staging_path(to.parent_path());
    if (util::copy_file_chunked(from, staging, [](std::uintmax_t) { return true; }) != util::CopyOutcome::Copied) {
        fs::remove(staging, ec);
        return false;
    }
    fs::rename(staging, to, ec);
    if (ec) {
        fs::remove(staging, ec);
        return false;
    }
    return true;
}

bool link_media(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    const auto media = media_root(from);
    bool all = true;
    for (auto it = fs::recursive_directory_iterator(media, fs::directory_options::follow_directory_symlink, ec);
         !ec && it != fs::end(it); it.increment(ec)) {
        // As it is named, not where a link leads: that is outside the library.
        const auto relative = it->path().lexically_relative(from);
        // Thumbnails are made again; a file sync is still fetching is not whole.
        if (is_local_only(relative) || it->path().extension() == ".part") {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        // What cannot be looked at (``none``) is tried, and fails the copy.
        const auto type = it->status(ec).type();
        if (type != fs::file_type::regular && type != fs::file_type::none) {
            continue;
        }
        const auto target = to / relative;
        fs::create_directories(target.parent_path(), ec);
        all = link_or_copy(it->path(), target) && all;
    }
    return all && !ec;
}

std::int64_t media_bytes(const fs::path& media, bool coming)
{
    std::int64_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(media, ec); !ec && it != fs::end(it); it.increment(ec)) {
        // A file gone meanwhile (one coming, named once whole) is passed by.
        std::error_code entry_ec;
        if (it->is_directory(entry_ec) && it->path().filename() == k_thumbs_dirname) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(entry_ec) && (coming || it->path().extension() != ".part")) {
            const auto size = it->file_size(entry_ec);
            if (!entry_ec) {
                total += static_cast<std::int64_t>(size);
            }
        }
    }
    return total;
}

std::string slugify(std::string_view name)
{
    std::string out;
    out.reserve(name.size());
    bool pending_dash = false;
    for (const char c : name) {
        if (util::is_alnum(c)) {
            if (pending_dash && !out.empty()) {
                out.push_back('-');
            }
            pending_dash = false;
            out.push_back(util::to_lower(c));
        } else {
            // Collapse every run of punctuation / whitespace into one dash, and
            // never emit a leading or trailing one.
            pending_dash = true;
        }
    }
    if (out.size() > 48) {
        out.resize(48);
        if (out.back() == '-') {
            out.pop_back();
        }
    }
    return out;
}

nlohmann::json LibraryEntry::to_json() const
{
    return nlohmann::json{
        {"id", id},
        {"name", name},
        {"path", root.generic_string()},
    };
}

std::optional<LibraryEntry> LibraryEntry::from_json(const nlohmann::json& j)
{
    LibraryEntry entry;
    entry.id = util::trim(json::str_or(j, "id"));
    entry.name = util::trim(json::str_or(j, "name"));
    entry.root = fs::path{json::str_or(j, "path")};
    if (entry.id.empty() || entry.root.empty()) {
        return std::nullopt;
    }
    if (entry.name.empty()) {
        entry.name = entry.id;
    }
    return entry;
}

fs::path LibraryEntry::database_file() const
{
    return library::database_file(root);
}

fs::path LibraryEntry::media_root() const
{
    return library::media_root(root);
}

LibraryRegistry::LibraryRegistry(fs::path data_dir)
    : data_dir_(std::move(data_dir))
    , file_(data_dir_ / std::string{k_registry_filename})
{
}

fs::path LibraryRegistry::registry_file() const
{
    return file_.path();
}

void LibraryRegistry::load()
{
    entries_.clear();
    active_id_.clear();
    load_error_.clear();

    const auto file = registry_file();
    const auto refuse = [&](const std::string& why,
                            std::string_view advice = "put it right, or move it aside to start a "
                                                      "new list, then open SeventhSlide again") {
        entries_.clear();
        active_id_.clear();
        load_error_ = "The library list " + file.string() + " " + why + ". It is left as it is: "
                      + std::string(advice) + ".";
    };

    const auto got = file_.read();
    // Not there is a first run; there but not readable is refused.
    switch (got.state) {
    case StoreFileRead::State::Missing:
        return;
    case StoreFileRead::State::Unreadable:
        refuse("cannot be read");
        return;
    case StoreFileRead::State::Damaged:
        refuse("is damaged");
        return;
    case StoreFileRead::State::Read:
        break;
    }
    const auto& doc = got.doc;
    if (!doc.contains("version") || !doc.contains("libraries") || !doc.at("libraries").is_array()) {
        refuse("is damaged");
        return;
    }
    if (const auto& version = doc.at("version"); version != k_registry_version) {
        refuse("is version " + version.dump() + ", which this build does not read",
               "open it with the newer SeventhSlide that wrote it");
        return;
    }
    // Every entry or none: one dropped would be lost at the next save.
    for (const auto& raw : doc.at("libraries")) {
        auto entry = LibraryEntry::from_json(raw);
        if (!entry) {
            refuse("lists a library without its id or folder");
            return;
        }
        if (id_taken(entry->id)) {
            refuse("lists the library \"" + entry->id + "\" twice");
            return;
        }
        entries_.push_back(std::move(*entry));
    }
    if (const auto it = doc.find("active"); it != doc.end() && it->is_string()) {
        active_id_ = it->get<std::string>();
    }
}

void LibraryRegistry::hold(std::string why)
{
    held_ = std::move(why);
}

bool LibraryRegistry::save() const
{
    // The file load refused may list every library this computer has.
    if (!load_error_.empty() || !held_.empty()) {
        return false;
    }
    nlohmann::json doc{
        {"version", k_registry_version},
        {"active", active_id_},
        {"libraries", nlohmann::json::array()},
    };
    for (const auto& entry : entries_) {
        doc["libraries"].push_back(entry.to_json());
    }
    return file_.write(doc);
}

const LibraryEntry* LibraryRegistry::find(std::string_view id) const
{
    return util::find_by(entries_, id, &LibraryEntry::id);
}

const LibraryEntry* LibraryRegistry::active() const
{
    return active_id_.empty() ? nullptr : find(active_id_);
}

bool LibraryRegistry::id_taken(std::string_view id) const
{
    return find(id) != nullptr;
}

std::string LibraryRegistry::unique_id(std::string_view base) const
{
    const auto slug = id_slug(base);
    for (int n = 1;; ++n) {
        auto candidate = nth_id(slug, n);
        if (!id_taken(candidate)) {
            return candidate;
        }
    }
}

bool LibraryRegistry::root_taken(const fs::path& root) const
{
    const auto target = normalized(root);
    return std::any_of(entries_.begin(), entries_.end(), [&](const LibraryEntry& e) {
        return normalized(e.root) == target;
    });
}

void LibraryRegistry::ensure_default()
{
    if (!load_error_.empty()) {
        return;
    }
    bool changed = false;
    if (entries_.empty()) {
        // A folder of its own, like every library the app creates, so nothing
        // else in the data directory is mistaken for this library's media.
        entries_.push_back(LibraryEntry{
            std::string{k_default_library_id},
            std::string{k_default_library_name},
            data_dir_ / std::string{k_libraries_dirname} / std::string{k_default_library_id},
        });
        changed = true;
    }
    if (find(active_id_) == nullptr) {
        active_id_ = entries_.front().id;
        changed = true;
    }
    if (changed) {
        (void)save();
    }
}

LibraryResult LibraryRegistry::set_active(std::string_view id)
{
    if (find(id) == nullptr) {
        return LibraryResult::failure("Unknown library");
    }
    if (active_id_ == id) {
        return LibraryResult::success(std::string{id});
    }
    const auto previous = std::exchange(active_id_, std::string{id});
    // Held, it is this run's alone.
    if (!save() && held_.empty()) {
        active_id_ = previous;
        return not_saved();
    }
    return LibraryResult::success(active_id_);
}

LibraryResult LibraryRegistry::create(std::string_view name)
{
    const auto clean = util::trim(name);
    if (clean.empty()) {
        return LibraryResult::failure("Library name cannot be empty");
    }
    // Never a folder that is there: one a library removed from the list left
    // behind holds that library's database, which "Add existing library"
    // takes back on purpose.
    const auto slug = id_slug(clean);
    const auto parent = data_dir_ / std::string{k_libraries_dirname};
    for (int n = 1;; ++n) {
        auto id = nth_id(slug, n);
        auto root = parent / id;
        if (id_taken(id) || root_taken(root)) {
            continue;
        }
        std::error_code ec;
        // A link to nowhere is there too.
        const auto there = fs::symlink_status(root, ec);
        if (!fs::status_known(there)) {
            return LibraryResult::failure("Could not create " + root.string() + ": "
                                          + parent.string() + " cannot be looked in");
        }
        if (!fs::exists(there)) {
            return add_entry(LibraryEntry{std::move(id), clean, std::move(root)}, "Could not create");
        }
    }
}

LibraryResult LibraryRegistry::attach(const fs::path& root, std::string_view name)
{
    if (root.empty()) {
        return LibraryResult::failure("Choose a folder for the library");
    }
    if (root_taken(root)) {
        return LibraryResult::failure("That folder is already a library");
    }

    auto clean = util::trim(name);
    if (clean.empty()) {
        clean = root.filename().string();
    }
    if (clean.empty()) {
        clean = "Library";
    }
    return add_entry(LibraryEntry{unique_id(clean), clean, normalized(root)}, "Could not use");
}

LibraryResult LibraryRegistry::add_entry(LibraryEntry entry, std::string_view could_not)
{
    // Refused before anything is made on disk, with the reason the list is.
    if (!load_error_.empty() || !held_.empty()) {
        return not_saved();
    }
    const fs::path root = entry.root;
    const fs::path media = media_root(root);
    std::error_code ec;
    const bool root_existed = fs::exists(root, ec);
    const bool media_existed = fs::exists(media, ec);
    fs::create_directories(media, ec);
    if (ec) {
        return LibraryResult::failure(std::string(could_not) + " " + root.string() + ": "
                                      + ec.message());
    }

    const std::string id = entry.id;
    entries_.push_back(std::move(entry));
    if (!save()) {
        entries_.pop_back();
        std::error_code cleanup;
        if (!media_existed) {
            fs::remove(media, cleanup);
        }
        if (!root_existed) {
            fs::remove(root, cleanup);
        }
        return not_saved();
    }
    return LibraryResult::success(id);
}

LibraryResult LibraryRegistry::not_saved() const
{
    if (!load_error_.empty()) {
        return LibraryResult::failure(load_error_);
    }
    return LibraryResult::failure(!held_.empty() ? held_ : "Could not write the library registry");
}

LibraryResult LibraryRegistry::rename(std::string_view id, std::string_view name)
{
    const auto clean = util::trim(name);
    if (clean.empty()) {
        return LibraryResult::failure("Library name cannot be empty");
    }
    const auto it = std::ranges::find(entries_, id, &LibraryEntry::id);
    if (it == entries_.end()) {
        return LibraryResult::failure("Unknown library");
    }
    if (it->name == clean) {
        return LibraryResult::success(it->id);
    }
    const auto previous = it->name;
    it->name = clean;
    if (!save()) {
        it->name = previous;
        return not_saved();
    }
    return LibraryResult::success(it->id);
}

LibraryResult LibraryRegistry::remove(std::string_view id)
{
    const auto it = std::ranges::find(entries_, id, &LibraryEntry::id);
    if (it == entries_.end()) {
        return LibraryResult::failure("Unknown library");
    }
    if (entries_.size() <= 1) {
        return LibraryResult::failure("The last library cannot be removed");
    }
    if (active_id_ == id) {
        return LibraryResult::failure("Switch to another library first");
    }

    // Files are deliberately left on disk - removing here only forgets the entry.
    const auto position = it - entries_.begin();
    auto backup = std::move(*it);
    entries_.erase(it);
    if (!save()) {
        // Back where it was: the list order is what the operator sees.
        entries_.insert(entries_.begin() + position, std::move(backup));
        return not_saved();
    }
    return LibraryResult::success(std::string{id});
}

bool LibraryRegistry::owns_folder(std::string_view id) const
{
    const auto* entry = find(id);
    if (entry == nullptr) {
        return false;
    }
    // Normalized, so a link in the libraries folder counts as where it points.
    const auto root = normalized(entry->root);
    if (root.parent_path() != normalized(data_dir_ / std::string{k_libraries_dirname})) {
        return false;
    }
    return std::none_of(entries_.begin(), entries_.end(), [&](const LibraryEntry& other) {
        if (other.id == entry->id) {
            return false;
        }
        const auto inside = normalized(other.root).lexically_relative(root);
        return !inside.empty() && *inside.begin() != "..";
    });
}

}  // namespace seventhslide::library
