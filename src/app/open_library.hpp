#pragma once

// The library that is open, and the registry it was opened from.
//
// It holds what lives exactly as long as one library, and the registry and this
// computer's own stores, which outlive any one.

#include "media_arrivals.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/style_profile_repository.hpp>
#include <seventhslide/db/style_profiles.hpp>
#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/library/console_store.hpp>
#include <seventhslide/library/destination_store.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/library/timer_run_store.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/output_config.hpp>

#include <QObject>
#include <QPointer>
#include <QScopeGuard>
#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

class OpenLibrary {
public:
    OpenLibrary() = default;
    ~OpenLibrary();

    // --- the registry (for the whole run) ---------------------------------
    /// Load the registry and every store that outlives a library, rooted at
    /// ``data_dir``, with a default library when there is none.
    /// ``beside_another`` is why this run leaves the library list and this
    /// computer's ids to another that has the data folder
    /// (already_running.hpp); empty when it has the folder itself.
    void load_registry(const std::filesystem::path& data_dir, const std::string& beside_another = {});
    /// Whether another running copy has the data folder: no file is taken for
    /// one nothing uses, as it may be the other's, except a theme's own files
    /// when it is saved.
    [[nodiscard]] bool beside_another() const noexcept { return beside_another_; }
    /// Null until ``load_registry`` (an in-memory database in tests has none).
    [[nodiscard]] library::LibraryRegistry* registry() noexcept { return registry_.get(); }
    [[nodiscard]] library::DestinationStore* destination_store() noexcept
    {
        return destination_store_.get();
    }
    /// Each library's Audio Mixer on this computer. Null until ``load_registry``.
    [[nodiscard]] library::AudioMixStore* audio_mix_store() noexcept
    {
        return audio_mix_store_.get();
    }
    /// How this computer's console is set up for each library (which stacks
    /// have a Preview). Null until ``load_registry``.
    [[nodiscard]] library::ConsoleStore* console_store() noexcept { return console_store_.get(); }
    /// How each library's timers run on this computer. Null until
    /// ``load_registry``. Only TimersController uses it, one thread at a time.
    [[nodiscard]] const library::TimerRunStore* timer_run_store() const noexcept
    {
        return timer_run_store_.get();
    }
    /// The tokens this computer has given programs that use the API. Null
    /// until ``load_registry``.
    [[nodiscard]] library::ApiTokenStore* api_token_store() noexcept { return api_token_store_.get(); }

    // --- the database ------------------------------------------------------
    [[nodiscard]] bool is_open() const noexcept { return db_.has_value(); }
    /// Null while no library is open.
    [[nodiscard]] db::Database* database() noexcept { return db_ ? &*db_ : nullptr; }
    /// Take the library's write lock, before reading what is to be changed:
    /// nothing else writes the library until it is committed. None while no
    /// library is open.
    [[nodiscard]] std::optional<db::Transaction> begin_change()
    {
        return db_ ? std::optional<db::Transaction>(std::in_place, *db_) : std::nullopt;
    }
    [[nodiscard]] db::ConfigRepository* config() noexcept { return config_.get(); }
    [[nodiscard]] db::StyleProfileRepository* profile_repository() noexcept
    {
        return profiles_.get();
    }
    [[nodiscard]] db::StyleProfileService* profile_service() noexcept
    {
        return profile_service_.get();
    }

    /// Take ``db`` (schema already checked) and open the repositories over it.
    /// It opens writable.
    db::Database& open(db::Database db);
    /// Nothing is written to the open library here (a viewer's): its
    /// connection refuses every write. False while none is open.
    [[nodiscard]] bool read_only() const noexcept { return read_only_; }
    /// Make the open library's connection refuse every write, or take them
    /// again. Throws ``db::DatabaseError`` when the connection cannot be set.
    void set_read_only(bool read_only);
    /// A sync holds the library for longer than the window can stand still (a
    /// joined snapshot, or many changes): until it does not, a write here waits
    /// only a moment for it, and then fails, saying that the library is busy.
    [[nodiscard]] bool held() const noexcept { return held_; }
    /// Let go of, what waited for it (``once_free``) is done at once.
    void set_held(bool held);
    /// Do ``work`` now, or while the library is held once it is not: for what ends
    /// work already done (an import's rows), and must not fail for a sync. Not done
    /// once ``owner`` is gone. It is done before the library closes, at the latest.
    void once_free(QObject* owner, std::function<void()> work);
    /// For the scope of what it returns, a write waits as long as it does while the
    /// library is not held: what is written now or never.
    [[nodiscard]] auto wait_in_full()
    {
        set_wait(false);
        return qScopeGuard([this] { set_wait(held_); });
    }
    /// Start switching style profiles over ``songs`` and the live ``outputs``,
    /// and make sure one profile is active (not on a read-only library). Call
    /// once the outputs are loaded.
    void start_profiles(db::SongRepository& songs, std::vector<model::OutputConfig>& outputs);
    /// Make sure one profile is active: what ``start_profiles`` left undone
    /// on a library read-only then. Throws when the write fails.
    void seed_profiles();
    /// Stop the profile service. It reads the song repository, so this comes
    /// before the controllers let go of theirs.
    void stop_profiles() noexcept;
    /// Drop the repositories and the database. The settings keep their last
    /// values until the next library loads its own.
    void close() noexcept;

    /// The background themes of every output, the library's and its programs',
    /// as stored; none while no library is open.
    [[nodiscard]] std::vector<model::ThemeEntry> background_themes();

    // --- the media folder --------------------------------------------------
    /// Root the media files sit under (``images/``, ``videos/`` beneath it).
    [[nodiscard]] const std::filesystem::path& media_root() const noexcept { return media_root_; }
    void set_media_root(std::filesystem::path root);
    /// ``media_root`` for a caller on another thread (Qt's pixmap reader).
    [[nodiscard]] std::filesystem::path media_root_any_thread() const;
    /// Absolute path of ``filename`` under ``subdir`` of the media root, or
    /// empty when it is not there. Only the leaf of ``filename`` counts, but
    /// for a Freeform's own file (``freeform::own_media_of``), which is in its
    /// owner's folder; the result never leaves the media root (symlinks
    /// included). Safe to call from any thread.
    [[nodiscard]] std::filesystem::path resolve_media_path(std::string_view subdir,
                                                           std::string_view filename) const;
    [[nodiscard]] MediaArrivals& arrivals() noexcept { return arrivals_; }
    [[nodiscard]] const MediaArrivals& arrivals() const noexcept { return arrivals_; }

    // --- settings ----------------------------------------------------------
    /// The open library's application settings (defaults while none is open).
    [[nodiscard]] model::AppSettings& settings() noexcept { return settings_; }
    /// Re-read the settings from the database (defaults without one).
    void load_settings();

    /// This computer's settings: the same whichever library is open. Defaults
    /// until ``load_registry``.
    [[nodiscard]] const model::MachineSettings& machine_settings() const noexcept
    {
        return machine_settings_;
    }
    /// Keep ``settings`` as this computer's. False when the machine store
    /// cannot be written, and then nothing changes. Without a store (an
    /// in-memory library in tests), or while its file is refused, they last
    /// the run.
    [[nodiscard]] bool save_machine_settings(model::MachineSettings settings);
    /// Null until ``load_registry``.
    [[nodiscard]] const library::MachineStore* machine_store() const noexcept
    {
        return machine_store_.get();
    }
    [[nodiscard]] library::MachineStore* machine_store() noexcept { return machine_store_.get(); }

    // --- what went wrong ---------------------------------------------------
    /// Why the last open failed, or a profile write that failed on the way
    /// out. Empty when nothing did.
    [[nodiscard]] const QString& last_error() const noexcept { return last_error_; }
    void set_last_error(QString message) { last_error_ = std::move(message); }

private:
    void set_wait(bool brief);

    std::unique_ptr<library::DestinationStore> destination_store_;
    std::unique_ptr<library::AudioMixStore> audio_mix_store_;
    std::unique_ptr<library::ConsoleStore> console_store_;
    std::unique_ptr<library::TimerRunStore> timer_run_store_;
    std::unique_ptr<library::MachineStore> machine_store_;
    std::unique_ptr<library::ApiTokenStore> api_token_store_;
    std::unique_ptr<library::LibraryRegistry> registry_;

    std::optional<db::Database> db_;
    std::unique_ptr<db::ConfigRepository> config_;
    std::unique_ptr<db::StyleProfileRepository> profiles_;
    std::unique_ptr<db::StyleProfileService> profile_service_;
    bool read_only_ = false;
    bool held_ = false;
    std::vector<std::pair<QPointer<QObject>, std::function<void()>>> waiting_;
    bool beside_another_ = false;

    std::filesystem::path media_root_;
    MediaArrivals arrivals_;
    /// The media root as other threads read it, and its ``weakly_canonical``
    /// form, worked out once the folder exists rather than on every lookup.
    mutable std::mutex shared_root_mutex_;
    std::filesystem::path shared_root_;
    mutable std::filesystem::path shared_resolved_root_;
    model::AppSettings settings_;
    model::MachineSettings machine_settings_;
    QString last_error_;
};

}  // namespace seventhslide::app
