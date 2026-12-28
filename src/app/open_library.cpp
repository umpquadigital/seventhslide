#include "open_library.hpp"

#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/freeform/own_media.hpp>

#include <algorithm>
#include <iterator>
#include <system_error>
#include <utility>

namespace seventhslide::app {

OpenLibrary::~OpenLibrary()
{
    close();
}

void OpenLibrary::load_registry(const std::filesystem::path& data_dir, const std::string& beside_another)
{
    beside_another_ = !beside_another.empty();
    destination_store_ = std::make_unique<library::DestinationStore>(data_dir);
    audio_mix_store_ = std::make_unique<library::AudioMixStore>(data_dir);
    console_store_ = std::make_unique<library::ConsoleStore>(data_dir);
    timer_run_store_ = std::make_unique<library::TimerRunStore>(data_dir);
    machine_store_ = std::make_unique<library::MachineStore>(data_dir);
    machine_store_->load();
    if (beside_another_) {
        machine_store_->hold(beside_another);
    }
    machine_settings_ = model::MachineSettings::from_json(
        machine_store_->settings().value_or(nlohmann::json::object()));
    // Beside another copy, which writes its tokens back whole: a token made
    // here would not last, and a write here could bring back one it revoked.
    api_token_store_ = std::make_unique<library::ApiTokenStore>(data_dir);
    if (beside_another_) {
        api_token_store_->hold();
    }
    registry_ = std::make_unique<library::LibraryRegistry>(data_dir);
    registry_->load();
    if (beside_another_) {
        registry_->hold(beside_another);
    }
    registry_->ensure_default();
}

namespace {

/// How long a write waits while the library is held: over in what the window can
/// stand still.
constexpr int k_brief_wait_ms = 250;

}  // namespace

db::Database& OpenLibrary::open(db::Database db)
{
    // A service still running reads the repositories replaced below.
    stop_profiles();
    db_ = std::move(db);
    read_only_ = false;
    held_ = false;
    config_ = std::make_unique<db::ConfigRepository>(*db_);
    profiles_ = std::make_unique<db::StyleProfileRepository>(*db_);
    return *db_;
}

void OpenLibrary::set_read_only(bool read_only)
{
    if (db_) {
        db_->exec(read_only ? "PRAGMA query_only = 1" : "PRAGMA query_only = 0");
    }
    read_only_ = read_only && db_.has_value();
}

void OpenLibrary::set_wait(bool brief)
{
    if (db_) {
        db_->set_busy_timeout(brief ? k_brief_wait_ms : db::k_busy_timeout_ms);
    }
}

void OpenLibrary::set_held(bool held)
{
    held_ = held && db_.has_value();
    set_wait(held_);
    if (held_) {
        return;
    }
    for (const auto& [owner, work] : std::exchange(waiting_, {})) {
        if (owner) {
            work();
        }
    }
}

void OpenLibrary::once_free(QObject* owner, std::function<void()> work)
{
    if (held_) {
        waiting_.emplace_back(owner, std::move(work));
    } else {
        work();
    }
}

void OpenLibrary::start_profiles(db::SongRepository& songs,
                                 std::vector<model::OutputConfig>& outputs)
{
    profile_service_ =
        std::make_unique<db::StyleProfileService>(*profiles_, songs, *config_, outputs);
    // A read-only library keeps the profiles its editors wrote.
    if (!read_only_) {
        profile_service_->ensure_seeded();
    }
}

void OpenLibrary::seed_profiles()
{
    if (profile_service_) {
        profile_service_->ensure_seeded();
    }
}

void OpenLibrary::stop_profiles() noexcept
{
    profile_service_.reset();
}

void OpenLibrary::close() noexcept
{
    profile_service_.reset();
    profiles_.reset();
    config_.reset();
    db_.reset();
    read_only_ = false;
    held_ = false;
}

std::vector<model::ThemeEntry> OpenLibrary::background_themes()
{
    std::vector<model::ThemeEntry> themes;
    if (!db_) {
        return themes;
    }
    const auto add = [&themes](std::vector<model::OutputConfig> outputs) {
        for (auto& output : outputs) {
            std::ranges::move(output.bg_themes, std::back_inserter(themes));
        }
    };
    add(config_->load_outputs());
    db::SignageRepository programs(*db_);
    for (const auto& program : programs.list_programs()) {
        add(programs.load_outputs(program.id));
    }
    return themes;
}

void OpenLibrary::set_media_root(std::filesystem::path root)
{
    {
        const std::lock_guard lock(shared_root_mutex_);
        shared_root_ = root;
        shared_resolved_root_.clear();
    }
    media_root_ = std::move(root);
}

std::filesystem::path OpenLibrary::media_root_any_thread() const
{
    const std::lock_guard lock(shared_root_mutex_);
    return shared_root_;
}

std::filesystem::path OpenLibrary::resolve_media_path(std::string_view subdir,
                                                      std::string_view filename) const
{
    namespace fs = std::filesystem;
    fs::path root;
    fs::path resolved_root;
    {
        const std::lock_guard lock(shared_root_mutex_);
        root = shared_root_;
        if (shared_resolved_root_.empty() && !root.empty()) {
            std::error_code ec;
            if (fs::is_directory(root, ec)) {
                shared_resolved_root_ = fs::weakly_canonical(root, ec);
                if (ec) {
                    shared_resolved_root_.clear();
                }
            }
        }
        resolved_root = shared_resolved_root_;
    }
    return freeform::media_file(root, resolved_root, subdir, filename);
}

bool OpenLibrary::save_machine_settings(model::MachineSettings settings)
{
    // With the file left as it is (or no id to write in one), they last the
    // run, and the operator was told when it was read (store_problems.hpp).
    if (machine_store_ && !machine_store_->save_settings(settings.to_json())
        && machine_store_->load_error().empty()) {
        return false;
    }
    machine_settings_ = std::move(settings);
    return true;
}

void OpenLibrary::load_settings()
{
    settings_ = config_ ? model::AppSettings::from_json(config_->load_settings())
                        : model::AppSettings{};
}

}  // namespace seventhslide::app
