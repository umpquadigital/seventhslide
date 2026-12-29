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

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/timer_names.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/exchange/adapt.hpp>
#include <seventhslide/exchange/bundle.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/file_copy.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/unique_name.hpp>

#include <QString>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;

[[nodiscard]] std::string extension_of(std::string_view name)
{
    return util::to_lower(fs::path(std::string(name)).extension().string());
}

using Extracted = FreeformImportController::Extracted;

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

    // The library's files of each size, read once.
    std::map<db::MediaKind, std::multimap<std::uint64_t, std::string>> by_size;
    // The rows' own files by size, hashed only when another of a size comes,
    // so the same bytes come in once and a file alone is read once.
    std::multimap<std::uint64_t, std::size_t> taken;
    std::map<fs::path, std::string> hashes;
    const auto sha_of = [&](const fs::path& path) -> const std::string& {
        auto& known = hashes[path];
        if (known.empty()) {
            known = crypto::sha256_hex_of_file(path, &cancelled).value_or("-");
        }
        return known;
    };
    for (std::size_t n = 0; n < plan.needs.size(); ++n) {
        const auto& need = plan.needs[n];
        // A row's own file goes to the library; an item's picture or video is
        // the item's own (freeform/own_media.hpp), staged where those are and
        // never matched to a library file.
        const bool own = !need.items.empty();
        const auto dir = plan.media_root
                         / std::string(own ? model::k_freeform_media_subdir : db::media_subdir(need.kind));
        fs::create_directories(dir, ec);
        if (!own && !by_size.contains(need.kind)) {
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
        const auto* zip = own ? &file.bundle : (file.package ? &*file.package : nullptr);
        const auto* entry = zip != nullptr ? zip->find(need.entry) : nullptr;
        if (entry == nullptr) {
            plan.error = FreeformImportController::tr("The file is damaged: some of its files are missing.");
            return;
        }
        auto& here = plan.got.emplace_back();
        here.staged.push_back(library::staging_path(dir));
        std::string why;
        const auto copied = zip->extract(*entry, here.staged.front(), progress, why);
        if (copied != util::CopyOutcome::Copied) {
            plan.error = q(why);  // empty when stopped
            return;
        }
        done += entry->size;
        if (own) {
            // A file for each further item too, so the commit, which runs on
            // the window's thread, copies nothing.
            while (here.staged.size() < need.items.size()) {
                if (cancelled.load()) {
                    return;
                }
                here.staged.push_back(library::staging_path(dir));
                if (!library::link_or_copy(here.staged.front(), here.staged.back())) {
                    plan.error = FreeformImportController::tr(
                        "A picture or video the file brings could not be copied for each item.");
                    return;
                }
            }
            continue;
        }

        const auto [lib_lo, lib_hi] = by_size[need.kind].equal_range(entry->size);
        const auto [own_lo, own_hi] = taken.equal_range(entry->size);
        if (lib_lo == lib_hi && own_lo == own_hi) {
            taken.emplace(entry->size, n);
            continue;
        }
        // A map's entries stay where they are as others are added.
        const std::string& sha = sha_of(here.staged.front());
        if (cancelled.load()) {
            return;
        }
        for (auto it = own_lo; it != own_hi && !here.same_as; ++it) {
            if (plan.needs[it->second].kind == need.kind
                && sha_of(plan.got[it->second].staged.front()) == sha) {
                here.same_as = it->second;
            }
        }
        for (auto it = lib_lo; !here.same_as && it != lib_hi; ++it) {
            if (sha_of(dir / it->second) == sha) {
                here.reuse = it->second;  // the staged copy stays until the commit
                break;
            }
        }
        if (here.same_as) {
            util::remove_quietly(here.staged.front());
            here.staged.clear();
        } else {
            taken.emplace(entry->size, n);
        }
    }
    for (const auto i : plan.fonts) {
        const auto& font = file.manifest.fonts[i];
        const auto* entry = file.bundle.find(font.entry);
        const auto to = local_path_from_qml(plan.font_dir->path()) / font.entry.substr(exchange::k_fonts_dir.size());
        std::string why;
        const auto copied =
            entry != nullptr ? file.bundle.extract(*entry, to, progress, why) : util::CopyOutcome::Failed;
        if (copied == util::CopyOutcome::Stopped) {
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
        for (const auto& file : adopted_) {
            util::remove_quietly(file.path);
        }
        for (const auto& path : moved_) {
            util::remove_quietly(path);
        }
        for (const auto& owner : owners_) {
            util::remove_quietly(freeform::own_media_dir(plan_.media_root, owner));  // when empty
        }
    }

    /// The files that came in to the library.
    [[nodiscard]] const std::vector<MediaImporter::Placed>& adopted() const noexcept { return adopted_; }
    /// The folder made for the service's files of each kind.
    [[nodiscard]] const std::map<db::MediaKind, std::int64_t>& service_folders() const noexcept
    {
        return service_folders_;
    }
    [[nodiscard]] qint64 service_id() const noexcept { return service_id_; }
    [[nodiscard]] int files_new() const noexcept
    {
        return static_cast<int>(adopted_.size()) + own_files_;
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
        const auto made = tree.create(
            util::unique_name(name, name, tree.children(std::nullopt), &model::Folder::name),
            std::nullopt);
        service_folders_.emplace(kind, made);
        return made;
    }

    /// The files: a library file with the same bytes where it is still the
    /// library's, else the copy taken out of the file. Filed in no folder
    /// yet: ``file_service_media`` does, in each row's order.
    void take_files()
    {
        std::vector<MediaImporter::StagedMedia> staged;
        std::vector<std::size_t> staged_need;
        for (std::size_t n = 0; n < plan_.got.size(); ++n) {
            const auto& got = plan_.got[n];
            const auto& need = plan_.needs[n];
            // An item's own go to each item's folder (``repoint_items``).
            if (!need.items.empty() || got.same_as) {
                continue;
            }
            if (!got.reuse.empty() && media_.get_file(need.kind, got.reuse)) {
                // Back in the library, if it was deleted from it while in use.
                media_.set_file_visible(need.kind, got.reuse, true);
                name_of_.emplace(need.entry, got.reuse);
                continue;
            }
            staged.push_back({.kind = need.kind,
                              .staged = got.staged.front(),
                              .extension = extension_of(need.entry),
                              .title = need.title});
            staged_need.push_back(n);
        }
        media_controller_.importer().adopt_staged_batch(staged, adopted_);
        for (std::size_t a = 0; a < adopted_.size(); ++a) {
            const auto n = staged_need[a];
            name_of_.emplace(plan_.needs[n].entry, adopted_[a].filename);
            plan_.got[n].staged.clear();  // the library's now
        }
        // The same bytes twice in the file: one library file.
        for (std::size_t n = 0; n < plan_.got.size(); ++n) {
            if (const auto same = plan_.got[n].same_as) {
                name_of_.emplace(plan_.needs[n].entry, library_name(plan_.needs[*same].entry));
            }
        }
    }

    /// A service's own files, filed in a folder of each kind named for it:
    /// each file once, and only files that came in.
    void file_service_media()
    {
        if (!plan_.add_service || !file_.rundown) {
            return;
        }
        std::set<std::pair<db::MediaKind, std::string>> filed;
        for (const auto& row : file_.rundown->rows) {
            const auto kind = kind_of(row.kind);
            const auto filename = library_name(row.file);
            if (kind && !filename.empty() && filed.emplace(*kind, filename).second) {
                (void)media_.add_folder_item(*kind, service_folder(*kind), filename);
            }
        }
    }

    /// Each item's files its own, in a folder of its own named by the uid
    /// it is stored under: an entry that did not come in is emptied.
    void repoint_items()
    {
        for (std::size_t i = 0; i < plan_.items.size(); ++i) {
            owners_.push_back(freeform::new_own_media_owner());
        }
        std::vector<std::map<std::string, std::string, std::less<>>> urls(plan_.items.size());
        for (std::size_t n = 0; n < plan_.needs.size(); ++n) {
            const auto& need = plan_.needs[n];
            if (need.items.empty()) {
                continue;
            }
            const auto name = freeform::new_own_media_name(need.title, extension_of(need.entry));
            for (std::size_t k = 0; k < need.items.size(); ++k) {
                const auto item = need.items[k];
                const auto dir = freeform::own_media_dir(plan_.media_root, owners_[item]);
                std::error_code ec;
                fs::create_directories(dir, ec);
                fs::rename(plan_.got[n].staged[k], dir / name, ec);
                if (ec) {
                    throw std::runtime_error("Could not move a picture into an imported item");
                }
                moved_.push_back(dir / name);
                urls[item].emplace(need.entry, freeform::own_media_url({owners_[item], name}));
            }
            ++own_files_;
        }
        for (std::size_t i = 0; i < plan_.items.size(); ++i) {
            exchange::point_at_entries(plan_.items[i].document, urls[i]);
            freeform::normalize(plan_.items[i].document);
        }
    }

    /// The items, in their folders: a new folder named as asked, the file's
    /// folders beneath it.
    void make_items()
    {
        auto tree = freeform_.folders();
        std::optional<std::int64_t> top;
        const auto unique_at = [&tree](std::optional<std::int64_t> parent, const std::string& name) {
            return util::unique_name(name, name, tree.children(parent), &model::Folder::name);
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
            // There: ``read_manifest`` refuses a file that names a folder it has not.
            const auto f = std::ranges::find(m.folders, key, &exchange::BundleFolder::key);
            const auto parent = self(self, f->parent);
            const auto made = tree.create(unique_at(parent, f->name), parent);
            folder_of.emplace(key, made);
            return made;
        };
        for (std::size_t i = 0; i < plan_.items.size(); ++i) {
            const auto& item = plan_.items[i];
            const auto& listed = m.items[item.index];
            model::FreeformItem row;
            row.name = model::freeform_name_or_untitled(listed.name.empty() ? item.document.name : listed.name);
            row.folder_id = folder_for(folder_for, listed.folder);
            row.tags = listed.tags;
            row.document = item.document.to_json();
            // Under the uid its files' folder is named by.
            (void)freeform_.create_item(row, owners_[i]);
        }
    }

    [[nodiscard]] std::string library_name(const std::string& file) const
    {
        const auto it = name_of_.find(file);
        return it != name_of_.end() ? it->second : std::string();
    }

    /// Row ``row``'s type and data as this build stores a row of its kind,
    /// through each kind's own codec; nullopt for a row not made (its item
    /// not imported).
    [[nodiscard]] std::optional<std::pair<std::string, json>> row_data(const exchange::RundownRow& row)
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
            data = model::image_item_data(library_name(row.file), row.title);
            break;
        case model::ContentKind::Video:
        case model::ContentKind::Audio:
            // ``read_rundown`` kept these only as booleans, and an audio row's
            // fades only as the fields they set.
            data = model::playback_item_data(library_name(row.file), row.title, row.data.value("loop", false));
            data["autoplay"] = row.data.value("autoplay", true);
            if (const auto it = row.data.find(model::k_audio_fades_key); it != row.data.end()) {
                data[std::string(model::k_audio_fades_key)] = *it;
            }
            break;
        case model::ContentKind::Web:
            data = model::web_item_data(model::web_page_from_item_data(row.data));
            break;
        case model::ContentKind::Live:
            data = model::live_item_data(model::live_source_from_item_data(row.data));
            break;
        case model::ContentKind::Divider:
            data = {{"title", row.title}};
            model::set_section(data, model::section_of({.item_type = type, .data = row.data}));
            break;
        case model::ContentKind::Empty:
            return std::nullopt;
        }
        if (const auto* stack = stack_here(stacks_, row.stack_id, row.stack_name)) {
            data["stack_id"] = stack->id;
        }
        return std::pair{std::move(type), std::move(data)};
    }

    /// A timer's uid by its name (``db::timer_name_key``).
    using TimerNames = std::map<QString, std::string>;

    /// Give the service made ``timers``, but one with no name or with that of
    /// one before it, which no clock could find.
    TimerNames make_timers(const std::vector<model::Timer>& timers)
    {
        db::TimerRepository repo(db_);
        TimerNames made;
        for (auto timer : timers) {
            const auto name = db::timer_name_key(timer.name);
            if (!name.isEmpty() && !made.contains(name)) {
                timer.service_id = service_id_;
                (void)repo.create(timer);
                made.emplace(name, timer.uid);
            }
        }
        return made;
    }

    /// ``display`` naming this library's output or stack; none when it has none.
    std::optional<model::DisplayAction> display_here(const exchange::RowDisplay& display) const
    {
        using Of = model::DisplayAction::Of;
        auto action = display.action;
        if (action.of == Of::All || name_here(action.id, action.of == Of::Output, display.stack_name)) {
            return action;
        }
        return std::nullopt;
    }

    /// Make ``id``, an output or else a stack of the package's, this library's;
    /// false when it has none.
    bool name_here(std::string& id, bool output, const std::string& stack_name) const
    {
        if (output) {
            const auto it = plan_.output_of.find(id);
            if (it == plan_.output_of.end()) {
                return false;
            }
            id = it->second;
            return true;
        }
        const auto* stack = stack_here(stacks_, id, stack_name);
        if (stack == nullptr) {
            return false;
        }
        id = stack->id;
        return true;
    }

    /// ``shows`` naming this library's output and stack; none when it lacks either.
    std::optional<model::OutputAction> output_here(const exchange::RowOutput& shows) const
    {
        auto action = shows.action;
        if (name_here(action.output_id, true, {})
            && (!model::works_stack(action.work) || name_here(action.id, false, shows.stack_name))) {
            return action;
        }
        return std::nullopt;
    }

    TimerNames library_timers()
    {
        TimerNames out;
        for (const auto& timer : db::TimerRepository(db_).list(std::nullopt)) {
            out.emplace(db::timer_name_key(timer.name), timer.uid);
        }
        return out;
    }

    void make_service()
    {
        if (!file_.rundown) {
            return;
        }
        const auto& r = *file_.rundown;
        const auto name = r.name.empty() ? std::string("Imported service") : r.name;
        service_id_ = services_.create_service(
            util::unique_name(name, name, services_.list_services(), &model::Service::name));
        if (!r.tags.empty()) {
            services_.set_service_tags(service_id_, r.tags);
        }
        // Set even when the package has none: a new service is dated now. What
        // cannot be read as a date is none.
        services_.set_service_at(service_id_, db::service_at_from_text(r.service_at).value_or(""));
        if (!plan_.audio_fades.empty()) {
            services_.set_service_audio_fades(service_id_, plan_.audio_fades);
        }
        const auto own_timers = make_timers(r.timers);
        const auto global_timers = library_timers();
        std::map<std::size_t, std::int64_t> row_id;  // place in the rundown -> the row made
        std::vector<json> data_of(r.rows.size());
        for (std::size_t at = 0; at < r.rows.size(); ++at) {
            auto made = row_data(r.rows[at]);
            if (!made) {
                continue;
            }
            row_id.emplace(at, services_.add_item(service_id_, made->first, made->second));
            data_of[at] = std::move(made->second);
        }
        for (const auto& [at, id] : row_id) {
            std::vector<model::Action> actions;
            for (const auto& action : r.rows[at].actions) {
                const auto had = actions.size();
                if (const auto* clear = std::get_if<exchange::RowClear>(&action)) {
                    if (const auto* stack = stack_here(stacks_, clear->stack_id, clear->stack_name)) {
                        actions.emplace_back(model::ClearAction{stack->id});
                    }
                } else if (const auto* play = std::get_if<exchange::RowPlay>(&action)) {
                    if (const auto played = row_id.find(play->row); played != row_id.end()) {
                        actions.emplace_back(model::PlayAction{played->second});
                    }
                } else if (const auto* works = std::get_if<exchange::RowTimer>(&action)) {
                    const auto& timers = works->of_service ? own_timers : global_timers;
                    if (const auto timer = timers.find(db::timer_name_key(works->name)); timer != timers.end()) {
                        actions.emplace_back(model::TimerAction{works->work, timer->second});
                    }
                } else if (const auto* display = std::get_if<exchange::RowDisplay>(&action)) {
                    if (auto here = display_here(*display)) {
                        actions.emplace_back(*std::move(here));
                    }
                } else if (const auto* message = std::get_if<model::MessageAction>(&action)) {
                    actions.emplace_back(*message);
                } else if (const auto* media = std::get_if<exchange::RowMedia>(&action)) {
                    if (const auto* stack = stack_here(stacks_, media->action.stack_id, media->stack_name)) {
                        actions.emplace_back(
                            model::MediaAction{media->action.work, stack->id, media->action.seconds});
                    }
                } else if (const auto* mixer = std::get_if<exchange::RowMixer>(&action)) {
                    auto here = mixer->action;
                    if (name_here(here.id, here.of == model::MixerAction::Of::Output, mixer->stack_name)) {
                        actions.emplace_back(std::move(here));
                    }
                } else if (const auto* shows = std::get_if<exchange::RowOutput>(&action)) {
                    if (auto here = output_here(*shows)) {
                        actions.emplace_back(*std::move(here));
                    }
                }
                if (actions.size() > had) {
                    actions.back().header_only = action.header_only;
                }
            }
            if (!actions.empty()) {
                model::ServiceItem item;
                item.data = std::move(data_of[at]);
                model::set_actions(item, actions);
                services_.replace_item_data(id, item.data);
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
    /// Each item's owner of its files, by place in ``plan_.items``.
    std::vector<std::string> owners_;
    std::map<db::MediaKind, std::int64_t> service_folders_;
    std::vector<MediaImporter::Placed> adopted_;
    /// The items' own files.
    std::vector<fs::path> moved_;
    /// How many files those are in the import, each counted once.
    int own_files_ = 0;
    qint64 service_id_ = -1;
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
    if (cancelled->load()) {
        return fail(stopped_text());
    }
    if (!plan->error.isEmpty()) {
        return fail(plan->error);
    }
    if (const auto why = why_not_here(); !why.isEmpty()) {
        return fail(why);
    }

    Committer committer(*plan, *open_library_.database(), *freeform_.repo(), *media_.media_repo(),
                        *library_.service_repo(), media_, session_.stack_defs());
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
        media_.importer().announce_placed(committer.adopted());
        for (const auto kind : std::views::keys(committer.service_folders())) {
            media_.refresh_folders(kind);
        }
        freeform_.rebuild_browser();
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
                                {QStringLiteral("items"), plan->add_items ? static_cast<int>(plan->items.size()) : 0},
                                {QStringLiteral("files"), committer.files_new()},
                                {QStringLiteral("fonts"), static_cast<int>(plan->font_files.size())},
                                {QStringLiteral("serviceId"), committer.service_id()},
                                {QStringLiteral("notes"), plan->notes},
                            });
}

}  // namespace seventhslide::app
