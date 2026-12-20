// The worker's half of an import of a Freeform file or a service package,
// and the commit that takes what it made into the library (see
// freeform_import_internal.hpp).

#include "freeform_import_internal.hpp"

#include "entry_error.hpp"
#include "font_controller.hpp"
#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "local_file_path.hpp"
#include "media_controller.hpp"
#include "media_importer.hpp"
#include "open_library.hpp"
#include "refusals.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/exchange/adapt.hpp>
#include <seventhslide/exchange/bundle.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/geom/canvas_presets.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/file_copy.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/unique_name.hpp>

#include <QByteArray>
#include <QMetaObject>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;

constexpr std::size_t k_hash_chunk = 1 << 20;

[[nodiscard]] std::string extension_of(std::string_view name)
{
    return util::to_lower(fs::path(std::string(name)).extension().string());
}

/// ``path``'s SHA-256, or nullopt when it cannot be read or ``cancelled`` is set.
[[nodiscard]] std::optional<std::string> sha256_of(const fs::path& path, const std::atomic<bool>& cancelled)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    crypto::Sha256 sha;
    std::string chunk(k_hash_chunk, '\0');
    while (in) {
        if (cancelled.load()) {
            return std::nullopt;
        }
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        if (in.gcount() > 0) {
            sha.update(std::string_view(chunk.data(), static_cast<std::size_t>(in.gcount())));
        }
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return sha.finish_hex();
}

/// ``yyyy-MM-ddTHH:mm:ss``, as a service's date is kept.
[[nodiscard]] bool looks_like_service_date(std::string_view s) noexcept
{
    constexpr std::string_view shape = "dddd-dd-ddTdd:dd:dd";
    if (s.size() != shape.size()) {
        return false;
    }
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (shape[i] == 'd' ? (s[i] < '0' || s[i] > '9') : s[i] != shape[i]) {
            return false;
        }
    }
    return true;
}

using Extracted = FreeformImportController::Extracted;
using Need = FreeformImportController::Need;
using Got = FreeformImportController::Got;

/// Worker thread: for each item's own file that more items than one name, a
/// staged file for each item after the first (``Got::copies``), so the
/// commit, which runs on the window's thread, copies nothing. False when it
/// was stopped or could not make one (``plan.error`` says why).
bool stage_copies(Extracted& plan, const std::atomic<bool>& cancelled)
{
    // Each item's own entry, as the need whose file it is.
    std::map<std::string, std::size_t, std::less<>> own_need;
    for (std::size_t n = 0; n < plan.needs.size(); ++n) {
        if (!plan.needs[n].loose) {
            own_need.emplace(plan.needs[n].entry, plan.got[n].same_as.value_or(n));
        }
    }
    // How many items name each one: an item that names it twice has it once.
    std::map<std::size_t, int> items_naming;
    for (const auto& item : plan.items) {
        std::set<std::size_t> named;
        for (const auto& entry : exchange::entries_named(item.document)) {
            if (const auto it = own_need.find(entry); it != own_need.end()) {
                named.insert(it->second);
            }
        }
        for (const auto n : named) {
            ++items_naming[n];
        }
    }
    for (const auto& [n, items] : items_naming) {
        auto& got = plan.got[n];
        if (got.staged.empty()) {
            continue;
        }
        for (int k = 1; k < items; ++k) {
            const auto copy = library::staging_path(got.staged.parent_path());
            std::error_code ec;
            if (plan.link_copies) {
                fs::create_hard_link(got.staged, copy, ec);
            }
            if (!plan.link_copies || ec) {
                const auto copied = util::copy_file_chunked(
                    got.staged, copy, [&](std::uintmax_t) { return !cancelled.load(); });
                if (copied != util::CopyOutcome::Copied) {
                    remove_quietly(copy);
                    if (copied == util::CopyOutcome::Stopped) {
                        plan.stopped = true;
                    } else {
                        plan.error = FreeformImportController::tr(
                            "A picture or video the file brings could not be copied for each item.");
                    }
                    return false;
                }
            }
            got.copies.push_back(copy);
        }
    }
    return true;
}

}  // namespace

void extract_files(Extracted& plan, const std::atomic<bool>& cancelled, const std::function<void(double)>& report)
{
    const auto& file = *plan.file;
    std::uint64_t total = 0;
    for (const auto& need : plan.needs) {
        total += need.size;
    }
    for (const auto i : plan.fonts) {
        total += file.manifest.fonts[i].size;
    }
    std::error_code ec;
    if (const auto space = fs::space(plan.media_root, ec); !ec && space.available < total + (64ull << 20)) {
        plan.error = FreeformImportController::tr("There is not room enough on the disk for the files it brings.");
        return;
    }
    std::uint64_t done = 0;
    const auto progress = [&](std::uintmax_t copied) {
        if (cancelled.load()) {
            return false;
        }
        report(total == 0 ? 1.0 : static_cast<double>(done + copied) / static_cast<double>(total));
        return true;
    };

    // The library's files of each size, read once, and the hashes known.
    std::map<db::MediaKind, std::multimap<std::uint64_t, std::string>> by_size;
    std::map<std::string, std::string> library_sha;
    // This import's own files by size, hashed only when another of a size
    // comes, so the same bytes come in once and a file alone is read once.
    std::multimap<std::uint64_t, std::size_t> taken;
    std::map<std::size_t, std::string> own_sha;
    const auto sha_of_need = [&](std::size_t n) -> const std::string& {
        auto& known = own_sha[n];
        if (known.empty()) {
            known = sha256_of(plan.got[n].staged, cancelled).value_or("-");
        }
        return known;
    };
    for (std::size_t n = 0; n < plan.needs.size(); ++n) {
        const auto& need = plan.needs[n];
        // A row's own file goes to the library; an item's picture or video is
        // the item's own (freeform/own_media.hpp), staged where those are and
        // never matched to a library file.
        const auto dir = need.loose ? plan.media_root / std::string(db::media_subdir(need.kind))
                                    : plan.media_root / std::string(model::k_freeform_media_subdir);
        fs::create_directories(dir, ec);
        if (need.loose && !by_size.contains(need.kind)) {
            auto& sizes = by_size[need.kind];
            for (const auto& name : plan.library_files[need.kind]) {
                std::error_code size_ec;
                const auto size = fs::file_size(dir / name, size_ec);
                if (!size_ec) {
                    sizes.emplace(static_cast<std::uint64_t>(size), name);
                }
            }
        }
        // A row's own file is in the package; a file without one has no such
        // row, and reads as damaged.
        const auto* zip = need.loose ? (file.package ? &*file.package : nullptr) : &file.bundle;
        const auto* entry = zip != nullptr ? zip->find(need.entry) : nullptr;
        if (entry == nullptr) {
            plan.error = FreeformImportController::tr("The file is damaged: some of its files are missing.");
            return;
        }
        Got got;
        got.staged = library::staging_path(dir);
        std::string why;
        const auto copied = zip->extract(*entry, got.staged, progress, why);
        if (copied == util::CopyOutcome::Stopped) {
            plan.stopped = true;
            return;
        }
        if (copied == util::CopyOutcome::Failed) {
            plan.error = q(why);
            return;
        }
        done += entry->size;
        plan.got.push_back(std::move(got));

        static const std::multimap<std::uint64_t, std::string> k_none;
        const auto& library = need.loose ? by_size[need.kind] : k_none;
        const auto [lib_lo, lib_hi] = library.equal_range(entry->size);
        const auto [own_lo, own_hi] = taken.equal_range(entry->size);
        if (lib_lo == lib_hi && own_lo == own_hi) {
            taken.emplace(entry->size, n);
            continue;
        }
        // A map's entries stay where they are as others are added.
        const std::string& sha = sha_of_need(n);
        if (cancelled.load()) {
            plan.stopped = true;
            return;
        }
        auto& here = plan.got[n];
        for (auto it = own_lo; it != own_hi && !here.same_as; ++it) {
            const auto& other = plan.needs[it->second];
            if (other.kind == need.kind && other.loose == need.loose && sha_of_need(it->second) == sha) {
                here.same_as = it->second;
            }
        }
        for (auto it = lib_lo; !here.same_as && it != lib_hi; ++it) {
            auto& known = library_sha[it->second];
            if (known.empty()) {
                known = sha256_of(dir / it->second, cancelled).value_or("-");
            }
            if (known == sha) {
                here.reuse = it->second;  // the staged copy stays until the commit
                break;
            }
        }
        if (here.same_as) {
            remove_quietly(here.staged);
            here.staged.clear();
        } else {
            taken.emplace(entry->size, n);
        }
    }
    if (!stage_copies(plan, cancelled)) {
        return;
    }
    for (const auto i : plan.fonts) {
        const auto& font = file.manifest.fonts[i];
        const auto* entry = file.bundle.find(font.entry);
        const auto to = local_path_from_qml(plan.font_dir->path()) / font.entry.substr(exchange::k_fonts_dir.size());
        std::string why;
        const auto copied =
            entry != nullptr ? file.bundle.extract(*entry, to, progress, why) : util::CopyOutcome::Failed;
        if (copied == util::CopyOutcome::Stopped) {
            plan.stopped = true;
            return;
        }
        if (copied == util::CopyOutcome::Failed) {
            plan.notes.push_back(FreeformImportController::tr("The font “%1” could not be read.").arg(q(font.family)));
            continue;
        }
        done += font.size;
        plan.font_files.push_back(to);
    }
}

namespace {

/// The GUI thread's half of an import: in one transaction, the folders, the
/// files, the items and the service; and what to undo if it does not commit.
class Committer {
public:
    Committer(Extracted& plan, db::Database& db, db::FreeformRepository& freeform, db::MediaRepository& media,
              db::ServiceRepository& services, MediaController& media_controller,
              const std::vector<model::StackDef>& stacks)
        : plan_(plan)
        , file_(*plan.file)
        , db_(db)
        , freeform_(freeform)
        , media_(media)
        , services_(services)
        , media_controller_(media_controller)
        , stacks_(stacks)
    {
    }

    /// Throws on a database error; ``undo`` then takes back what was moved.
    void run()
    {
        db::Transaction tx(db_);
        take_files();
        file_service_media();
        repoint_items();
        if (plan_.add_items) {
            make_items();
        }
        if (plan_.add_service) {
            make_service();
        }
        tx.commit();
    }

    /// After a throw: the files moved into the library's folders go again.
    void undo()
    {
        for (const auto& path : moved_) {
            remove_quietly(path);
        }
        for (const auto& owner : owners_) {
            std::error_code ec;
            fs::remove(freeform::own_media_dir(plan_.media_root, owner), ec);  // when empty
        }
    }

    [[nodiscard]] const std::vector<MediaImporter::StagedMedia>& adopted() const noexcept { return adopted_; }
    [[nodiscard]] const std::vector<std::string>& adopted_names() const noexcept { return adopted_names_; }
    [[nodiscard]] const std::set<db::MediaKind>& folders_made() const noexcept { return folders_made_; }
    [[nodiscard]] qint64 service_id() const noexcept { return service_id_; }
    [[nodiscard]] int items_made() const noexcept { return items_made_; }
    [[nodiscard]] int files_new() const noexcept
    {
        return static_cast<int>(adopted_names_.size()) + own_files_;
    }

private:
    std::int64_t service_folder(db::MediaKind kind)
    {
        if (const auto it = service_folders_.find(kind); it != service_folders_.end()) {
            return it->second;
        }
        auto tree = media_.folders(kind);
        const std::string rundown_name = file_.rundown ? file_.rundown->name : std::string();
        const std::string name = rundown_name.empty() ? std::string("Imported") : rundown_name;
        const auto taken = util::taken_names(tree.children(std::nullopt), &model::Folder::name);
        const auto made = tree.create(util::unique_name(name, name, taken), std::nullopt);
        service_folders_.emplace(kind, made);
        folders_made_.insert(kind);
        return made;
    }

    /// The files: a library file with the same bytes where it is still the
    /// library's, else the copy taken out of the file. Filed in no folder
    /// yet: ``file_service_media`` does, in each row's order.
    void take_files()
    {
        std::vector<std::size_t> adopted_need;
        for (std::size_t n = 0; n < plan_.got.size(); ++n) {
            const auto& got = plan_.got[n];
            const auto& need = plan_.needs[n];
            if (!need.loose) {
                // An item's own: placed in each item's folder (``own_files``).
                need_of_entry_.emplace(need.entry, n);
                continue;
            }
            if (got.same_as) {
                continue;
            }
            if (!got.reuse.empty() && media_.get_file(need.kind, got.reuse)) {
                // Back in the library, if it was deleted from it while in use.
                media_.set_file_visible(need.kind, got.reuse, true);
                name_of_.emplace(need.entry, got.reuse);
                continue;
            }
            MediaImporter::StagedMedia staged;
            staged.kind = need.kind;
            staged.staged = got.staged;
            staged.extension = extension_of(need.entry);
            staged.title = need.title;
            adopted_.push_back(std::move(staged));
            adopted_need.push_back(n);
        }
        adopted_names_ = media_controller_.importer().adopt_staged_batch(adopted_, moved_);
        for (std::size_t a = 0; a < adopted_names_.size(); ++a) {
            const auto n = adopted_need[a];
            name_of_.emplace(plan_.needs[n].entry, adopted_names_[a]);
            plan_.got[n].staged.clear();  // the library's now
        }
        // The same bytes twice in the file: one library file.
        for (std::size_t n = 0; n < plan_.got.size(); ++n) {
            if (!plan_.needs[n].loose) {
                continue;
            }
            if (const auto same = plan_.got[n].same_as) {
                if (const auto it = name_of_.find(plan_.needs[*same].entry); it != name_of_.end()) {
                    const auto filename = it->second;
                    name_of_.emplace(plan_.needs[n].entry, filename);
                }
            }
        }
    }

    /// A service's own files, filed in a folder of each kind named for it,
    /// an image-folder row's in a folder of its own beneath, in the row's
    /// order; each file once a folder, and only files that came in.
    void file_service_media()
    {
        if (!plan_.add_service || !file_.rundown) {
            return;
        }
        std::set<std::pair<std::int64_t, std::string>> filed;
        const auto file_into = [&](db::MediaKind kind, std::int64_t folder, const std::string& filename) {
            if (filed.emplace(folder, filename).second) {
                (void)media_.add_folder_item(kind, folder, filename);
            }
        };
        const auto& rows = file_.rundown->rows;
        for (std::size_t at = 0; at < rows.size(); ++at) {
            const auto& row = rows[at];
            const auto kind_here = kind_of(row.kind);
            if (!kind_here) {
                continue;
            }
            const db::MediaKind kind = *kind_here;
            std::vector<std::string> names;
            for (const auto& file : row.files) {
                if (const auto it = name_of_.find(file); it != name_of_.end()) {
                    names.push_back(it->second);
                }
            }
            if (names.empty()) {
                continue;
            }
            if (row.kind == model::ContentKind::ImageFolder) {
                const auto parent = service_folder(kind);
                auto tree = media_.folders(db::MediaKind::Image);
                const auto wanted = row.data.value("folder_name", row.title);
                const auto name = wanted.empty() ? (row.title.empty() ? std::string("Pictures") : row.title) : wanted;
                const auto taken = util::taken_names(tree.children(parent), &model::Folder::name);
                const auto sub = tree.create(util::unique_name(name, name, taken), parent);
                row_folder_.emplace(at, sub);
                for (const auto& filename : names) {
                    file_into(kind, sub, filename);
                }
            } else {
                file_into(kind, service_folder(kind), names.front());
            }
        }
    }

    /// Each item's files its own, in a folder of its own named by the uid
    /// it is stored under: an entry that did not come in is emptied.
    void repoint_items()
    {
        owners_.clear();
        for (auto& item : plan_.items) {
            const auto owner = freeform::new_own_media_owner();
            std::map<std::string, std::string, std::less<>> urls;
            for (const auto& entry : exchange::entries_named(item.document)) {
                if (auto url = own_file(entry, owner); !url.empty()) {
                    urls.emplace(entry, std::move(url));
                }
            }
            exchange::point_at_entries(item.document, urls);
            freeform::normalize(item.document);
            owners_.push_back(owner);
        }
    }

    /// The file ``entry`` names, in ``owner``'s folder: the staged file moved
    /// there the first time, and one of the further files the worker staged
    /// (``Got::copies``) for each item after, under the one name. Its URL, or
    /// empty when it did not come in.
    [[nodiscard]] std::string own_file(const std::string& entry, const std::string& owner)
    {
        const auto found = need_of_entry_.find(entry);
        if (found == need_of_entry_.end()) {
            return {};
        }
        auto n = found->second;
        if (const auto same = plan_.got[n].same_as) {
            n = *same;
        }
        const auto& need = plan_.needs[n];
        auto& got = plan_.got[n];
        const auto dir = freeform::own_media_dir(plan_.media_root, owner);
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (const auto placed = own_placed_.find(n); placed != own_placed_.end()) {
            const auto name = placed->second.filename().string();
            const auto to = dir / name;
            if (!fs::exists(to, ec)) {
                if (got.copies.empty()) {
                    throw std::logic_error("No file was staged for a further item naming a picture");
                }
                fs::rename(got.copies.back(), to, ec);
                if (ec) {
                    throw std::runtime_error("Could not move a picture into an imported item");
                }
                got.copies.pop_back();
                moved_.push_back(to);
            }
            return freeform::own_media_url({owner, name});
        }
        if (got.staged.empty()) {
            return {};
        }
        const auto name = freeform::new_own_media_name(need.title, extension_of(need.entry));
        const auto to = dir / name;
        fs::rename(got.staged, to, ec);
        if (ec) {
            throw std::runtime_error("Could not move a picture into an imported item");
        }
        got.staged.clear();  // the item's now
        moved_.push_back(to);
        own_placed_.emplace(n, to);
        ++own_files_;
        return freeform::own_media_url({owner, name});
    }

    /// The items, in their folders: a new folder named as asked, the file's
    /// folders beneath it.
    void make_items()
    {
        auto tree = freeform_.folders();
        std::optional<std::int64_t> top;
        const auto unique_at = [&tree](std::optional<std::int64_t> parent, const std::string& name) {
            const auto taken = util::taken_names(tree.children(parent), &model::Folder::name);
            return util::unique_name(name, name, taken);
        };
        if (!plan_.folder_name.empty() && !plan_.items.empty()) {
            top = tree.create(unique_at(std::nullopt, plan_.folder_name), std::nullopt);
        }
        std::map<std::string, std::int64_t, std::less<>> folder_of;
        const auto& m = file_.manifest;
        const auto folder_for = [&](const auto& self, const std::string& key) -> std::optional<std::int64_t> {
            if (key.empty()) {
                return top;
            }
            if (const auto it = folder_of.find(key); it != folder_of.end()) {
                return it->second;
            }
            const auto f = std::ranges::find(m.folders, key, &exchange::BundleFolder::key);
            if (f == m.folders.end()) {
                return top;
            }
            const auto parent = self(self, f->parent);
            const auto made = tree.create(unique_at(parent, f->name), parent);
            folder_of.emplace(key, made);
            return made;
        };
        for (std::size_t i = 0; i < plan_.items.size(); ++i) {
            const auto& item = plan_.items[i];
            const auto& listed = m.items[item.index];
            model::FreeformItem row;
            row.name = listed.name.empty() ? item.document.name : listed.name;
            row.folder_id = folder_for(folder_for, listed.folder);
            row.tags = listed.tags;
            row.document = item.document.to_json();
            // Under the uid its files' folder is named by.
            (void)freeform_.create_item(row, owners_[i]);
            ++items_made_;
        }
    }

    [[nodiscard]] std::string stack_here(const exchange::RundownRow& row) const
    {
        if (row.stack_id.empty()) {
            return {};
        }
        for (const auto& d : stacks_) {
            if (d.id == row.stack_id) {
                return d.id;
            }
        }
        for (const auto& d : stacks_) {
            if (!row.stack_name.empty() && util::iequals(d.name, row.stack_name)) {
                return d.id;
            }
        }
        return {};
    }

    [[nodiscard]] std::string library_name(const std::vector<std::string>& files) const
    {
        if (files.empty()) {
            return {};
        }
        const auto it = name_of_.find(files.front());
        return it != name_of_.end() ? it->second : std::string();
    }

    /// Row ``row``'s type and data as this build stores a row of its kind,
    /// through each kind's own codec; nullopt for a row not made (its item
    /// not imported).
    [[nodiscard]] std::optional<std::pair<std::string, json>> row_data(std::size_t at, const exchange::RundownRow& row)
    {
        std::string type(model::to_string(row.kind));
        json data;
        switch (row.kind) {
        case model::ContentKind::Song:
        case model::ContentKind::Bible:
        case model::ContentKind::Freeform: {
            const auto it = plan_.item_of_entry.find(row.item);
            if (it == plan_.item_of_entry.end()) {
                return std::nullopt;
            }
            model::FreeformItem snapshot;
            snapshot.name = row.title;
            snapshot.document = plan_.items[it->second].document.to_json();
            data = model::freeform_item_data(snapshot);
            type = std::string(model::k_item_type_freeform);
            break;
        }
        case model::ContentKind::Image:
            data = model::image_item_data(library_name(row.files), row.title);
            break;
        case model::ContentKind::Video:
        case model::ContentKind::Audio:
            // ``read_rundown`` kept these only as booleans, and an audio row's
            // fades only as the fields they set.
            data = model::playback_item_data(library_name(row.files), row.title, row.data.value("loop", false));
            data["autoplay"] = row.data.value("autoplay", true);
            if (const auto it = row.data.find(model::k_audio_fades_key); it != row.data.end()) {
                data[std::string(model::k_audio_fades_key)] = *it;
            }
            break;
        case model::ContentKind::ImageFolder: {
            // The folder's own codec, reading the folder as this transaction made it.
            const auto folder = row_folder_.find(at);
            auto made = folder != row_folder_.end() ? media_controller_.image_folder_data(folder->second)
                                                    : std::nullopt;
            data = made ? std::move(*made)
                        : json{{"folder_id", -1},
                               {"folder_name", row.data.value("folder_name", row.title)},
                               {"images", json::array()}};
            break;
        }
        case model::ContentKind::Web: {
            auto page = model::web_page_from_item_data(row.data);
            page.id.reset();
            if (!pages_) {
                pages_ = db::WebPageRepository(db_).all_items();
            }
            for (const auto& p : *pages_) {
                if (p.url == page.url) {
                    page.id = p.id;
                    break;
                }
            }
            data = model::web_item_data(page);
            break;
        }
        case model::ContentKind::Live:
            data = model::live_item_data(model::live_source_from_item_data(row.data));
            break;
        case model::ContentKind::Divider:
            data = {{"title", row.title}};
            break;
        case model::ContentKind::Empty:
            return std::nullopt;
        }
        if (const auto stack = stack_here(row); !stack.empty()) {
            data["stack_id"] = stack;
        }
        return std::pair{std::move(type), std::move(data)};
    }

    void make_service()
    {
        if (!file_.rundown) {
            return;
        }
        const auto& r = *file_.rundown;
        const auto taken = util::taken_names(services_.list_services(), &model::Service::name);
        const auto name = r.name.empty() ? std::string("Imported service") : r.name;
        service_id_ = services_.create_service(util::unique_name(name, name, taken));
        if (!r.tags.empty()) {
            services_.set_service_tags(service_id_, r.tags);
        }
        // A date as services keep them; any other is left off.
        if (looks_like_service_date(r.service_at)) {
            services_.set_service_at(service_id_, r.service_at);
        }
        if (!plan_.audio_fades.empty()) {
            services_.set_service_audio_fades(service_id_, plan_.audio_fades);
        }
        std::map<std::size_t, std::int64_t> row_id;  // place in the rundown -> the row made
        std::vector<json> data_of(r.rows.size());
        for (std::size_t at = 0; at < r.rows.size(); ++at) {
            auto made = row_data(at, r.rows[at]);
            if (!made) {
                continue;
            }
            row_id.emplace(at, services_.add_item(service_id_, made->first, made->second));
            data_of[at] = std::move(made->second);
        }
        // Rows that go live together, among those made.
        for (std::size_t at = 0; at < r.rows.size(); ++at) {
            const auto made = row_id.find(at);
            if (made == row_id.end() || r.rows[at].also_play.empty()) {
                continue;
            }
            std::vector<std::int64_t> ids;
            for (const auto other : r.rows[at].also_play) {
                if (const auto it = row_id.find(other); it != row_id.end()) {
                    ids.push_back(it->second);
                }
            }
            if (!ids.empty()) {
                model::ServiceItem item;
                item.data = data_of[at];
                model::set_service_item_also_play(item, std::move(ids));
                services_.replace_item_data(made->second, item.data);
            }
        }
    }

    Extracted& plan_;
    const exchange::OpenedFile& file_;
    db::Database& db_;
    db::FreeformRepository& freeform_;
    db::MediaRepository& media_;
    db::ServiceRepository& services_;
    MediaController& media_controller_;
    const std::vector<model::StackDef>& stacks_;

    std::map<std::string, std::string, std::less<>> name_of_;  // entry -> library name
    /// An item's file by entry -> its need.
    std::map<std::string, std::size_t, std::less<>> need_of_entry_;
    /// Each need of an item's placed: where it was moved first.
    std::map<std::size_t, fs::path> own_placed_;
    /// Each item's owner of its files, by place in ``plan_.items``.
    std::vector<std::string> owners_;
    int own_files_ = 0;
    /// Each image-folder row's own folder, by place in the rundown.
    std::map<std::size_t, std::int64_t> row_folder_;
    std::map<db::MediaKind, std::int64_t> service_folders_;
    std::set<db::MediaKind> folders_made_;
    std::vector<MediaImporter::StagedMedia> adopted_;
    std::vector<std::string> adopted_names_;
    std::vector<fs::path> moved_;
    std::optional<std::vector<model::WebPage>> pages_;
    qint64 service_id_ = -1;
    int items_made_ = 0;
};

}  // namespace

void FreeformImportController::commit(qint64 id, const std::shared_ptr<Extracted>& plan,
                                      const CancelFlag& cancelled)
{
    set_busy(false);
    const auto fail = [&](const QString& why) {
        plan->discard_staged();
        emit importFinished(id, {{QStringLiteral("ok"), false}, {QStringLiteral("error"), why}});
    };
    if (plan->stopped || cancelled->load()) {
        return fail(stopped_text());
    }
    if (!plan->error.isEmpty()) {
        return fail(plan->error);
    }
    if (plan->library != library_key() || !why_not_here().isEmpty()) {
        return fail(tr("The library changed while the file was imported."));
    }
    auto* db = open_library_.database();
    auto* freeform_repo = freeform_.repo();
    auto* media_repo = media_.media_repo();
    auto* service_repo = library_.service_repo();
    if (db == nullptr || freeform_repo == nullptr || media_repo == nullptr || service_repo == nullptr) {
        return fail(refusal::no_library());
    }

    Committer committer(*plan, *db, *freeform_repo, *media_repo, *service_repo, media_, session_.stack_defs());
    try {
        committer.run();
    } catch (const std::exception& ex) {
        committer.undo();
        return fail(report_entry_error("import", ex));
    }
    // A reused file's copy is not needed.
    plan->discard_staged();

    // What shows the new rows is read again; the import has happened
    // whatever a refresh says.
    try {
        media_.importer().announce_adopted(committer.adopted(), committer.adopted_names());
        for (const auto kind : committer.folders_made()) {
            media_.refresh_folders(kind);
        }
        freeform_.rebuild_freeform_browser();
        if (committer.service_id() >= 0) {
            library_.refresh_services();
        }
    } catch (const std::exception& ex) {
        plan->notes.push_back(report_entry_error("import refresh", ex));
    }
    if (!plan->font_files.empty()) {
        // The font controller holds the folder until it has read them.
        fonts_.add_files_keeping(plan->font_files, plan->font_dir);
    }
    if (plan->file == read_) {
        discardRead();
    }
    emit importFinished(id, {
                                {QStringLiteral("ok"), true},
                                {QStringLiteral("items"), committer.items_made()},
                                {QStringLiteral("files"), committer.files_new()},
                                {QStringLiteral("fonts"), static_cast<int>(plan->font_files.size())},
                                {QStringLiteral("serviceId"), committer.service_id()},
                                {QStringLiteral("notes"), plan->notes},
                            });
}

}  // namespace seventhslide::app
