// The two laws a sync rests on, over the app's own repositories: a library
// nobody touched has nothing to send, and what a user did, sent and shown
// again, is what they left (sync/capture.hpp, sync/projection_writer.hpp).
// Three computers edit one library at random, every table that syncs among
// what they edit, and give each other their files late and in any order, or a
// snapshot of all they hold.

#include "random_edits.hpp"
#include "sent_files.hpp"
#include "snapshots.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/folder_tree.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/style_profile_repository.hpp>
#include <seventhslide/db/style_profiles.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/model/timer.hpp>
#include <seventhslide/model/web_page.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/projection_writer.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using sync::FileChanges;
using sync::RecordId;

namespace {

using nlohmann::json;
using Rows = std::map<RecordId, json>;

/// Every record of the library, whole.
Rows all_rows(db::Database& db)
{
    Rows out;
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(db, table)) {
            out.emplace(RecordId{std::string(table), key}, db::read_record(db, table, key).value());
        }
    }
    return out;
}

/// One computer's library.
struct Site : test::StateLibrary {
    explicit Site(std::string name)
        : machine(std::move(name))
    {
    }

    std::string machine;
    test::TempDir media;
    /// Its files, each capture's together.
    std::vector<std::vector<FileChanges>> sent;
};

class World {
public:
    explicit World(unsigned seed)
        : dice_(seed)
        , edits_(seed, test::RandomEdits::Kinds::Wider)
    {
        // The library is made on the first; the others join it.
        edits_.fill(sites[0].db);
        edits_.fill_more(sites[0].db, sites[0].media.path);
        for (int kind = 0; kind < k_kinds; ++kind) {
            edit_more(sites[0], kind);
        }
        // Written with the schema, before there was a trigger to mark it.
        sites[0].db.exec("UPDATE library_meta SET value = value");
        db::set_library_flag(sites[0].db, db::k_bundled_fonts_key);
        for (auto* joining : {&sites[1], &sites[2]}) {
            joining->joins();
            test::set_library_uid(joining->db, db::library_uid(sites[0].db));
        }
        send(sites[0]);
        receive(sites[1], sites[0], 1);
        receive_snapshot(sites[2], sites[0]);
        written.clear();
        make_and_delete_one_of_each(sites[1]);
    }

    void step()
    {
        auto& site = dice_.of(sites);
        switch (dice_.below(4)) {
        case 0: send(site); break;
        case 1: {
            auto& from = dice_.of(sites);
            if (dice_.one_in(4)) {
                receive_snapshot(site, from);
            } else {
                receive(site, from, 1 + dice_.below(2));
            }
            break;
        }
        default:
            if (dice_.one_in(2)) {
                edits_.edit(site.db, site.media.path);
            } else {
                edit_more(site, static_cast<int>(dice_.below(k_kinds)));
            }
            break;
        }
    }

    /// Everything goes everywhere, and all show the same.
    void settle()
    {
        for (auto& site : sites) {
            send(site);
        }
        for (auto& site : sites) {
            for (const auto& other : sites) {
                receive(site, other, other.sent.size());
            }
        }
        for (auto& site : sites) {
            CHECK(site.view == sites[0].view);
            check_same_rows(site);
        }
    }

    std::array<Site, 3> sites = {Site("ada"), Site("ben"), Site("cam")};
    /// The tables a record of which was made or written, and deleted, once all
    /// had the library.
    std::set<std::string> written;
    std::set<std::string> deleted;

private:
    static constexpr int k_kinds = 15;

    void fold(Site& site, const std::vector<FileChanges>& files)
    {
        site.fold(files);
        check_nothing_done(site);
    }

    void check_nothing_done(Site& site)
    {
        db::SyncBookkeeping(site.db).clear_marks();
        site.check_shown();
        // L1. The rows are compared one and all, whatever the marks say.
        INFO("on " << site.machine);
        CHECK_FALSE(site.captured(site.machine, every_record(site.db, site.view)));
    }

    /// What ``site``'s user did becomes files, and is shown as they left it.
    void send(Site& site)
    {
        if (dice_.one_in(2)) {
            site.state = site.storage.load();
            CHECK(view_of(site.state) == site.view);
        } else {
            site.state.values.clear();
        }
        const auto changes = site.captured(site.machine, records_to_compare(site.db, site.view));
        const auto unmarked = site.captured(site.machine, every_record(site.db, site.view));
        REQUIRE(changes.has_value() == unmarked.has_value());
        if (!changes) {
            db::SyncBookkeeping(site.db).clear_marks();
            return;
        }
        CHECK(changes_of(*changes) == changes_of(*unmarked));
        for (const auto& [id, change] : changes->records) {
            if (!change.touched) {
                written.insert(id.table);
            }
        }
        if (changes->deleted) {
            for (const auto& [id, ties] : changes->deleted->records) {
                deleted.insert(id.table);
            }
        }
        const auto left = all_rows(site.db);
        const auto before = site.view;
        auto files = test::capture_as_read(split(*changes, dice_.one_in(4) ? 1000 : 1'000'000),
                                           db::library_uid(site.db));
        CHECK(files.back().last == files.back().file.sequence);
        fold(site, files);
        check_round_trip(site, *changes, before, left);
        site.sent.push_back(std::move(files));
    }

    /// L2: the rows are as their user left them, but for what this very work
    /// hides or moves.
    void check_round_trip(Site& site, const FileChanges& changes, const sync::StateView& before, const Rows& left)
    {
        const auto now = all_rows(site.db);
        const auto said = [&changes](const RecordId& id) {
            const auto change = changes.records.find(id);
            return change != changes.records.end()
                   && (change->second.created || !change->second.words.empty()
                       || std::ranges::any_of(change->second.fields, [](const auto& f) { return !f.second.cut; }));
        };
        if (changes.deleted) {
            for (const auto& [id, ties] : changes.deleted->records) {
                INFO(id.table << " " << id.key << " is deleted");
                CHECK_FALSE(left.contains(id));
            }
        }
        for (const auto& [id, change] : changes.records) {
            if (change.created) {
                INFO(id.table << " " << id.key << " is made");
                CHECK(left.contains(id));
                CHECK_FALSE(before.shows(id));
            }
        }
        std::set<RecordId> hidden;
        for (const auto& [id, row] : left) {
            if (!now.contains(id)) {
                INFO(id.table << " " << id.key << " went");
                CHECK(before.shows(id));
                CHECK_FALSE(said(id));
                CHECK_FALSE((changes.records.contains(id) && changes.records.at(id).touched));
                hidden.insert(id);
            }
        }
        for (const auto& [id, row] : now) {
            INFO(id.table << " " << id.key);
            REQUIRE(left.contains(id));
            for (const auto& [field, value] : row.items()) {
                const auto was = sync::without_names(id, field, left.at(id).at(field),
                                               [&hidden](const RecordId& named) { return !hidden.contains(named); });
                if (sync::same_value(id, field, value, was)) {
                    continue;
                }
                INFO(field << ": " << value << ", left as " << was);
                // Of two owners it was moved into at once it reads the other,
                // or is cut at the top of a circle that makes.
                const auto* ref = db::column_reference(id.table, field);
                REQUIRE(ref != nullptr);
                CHECK_FALSE(said(id));
                const auto kept = kept_owner_writes(site.state, site.state.records.at(id), field);
                CHECK((kept.size() > 1 || site.view.records.at(id).cut_from));
            }
        }
    }

    /// The next ``captures`` of ``from`` go to ``site``, after its own work.
    void receive(Site& site, const Site& from, std::size_t captures)
    {
        if (&site == &from) {
            return;
        }
        send(site);
        std::vector<FileChanges> batch;
        for (const auto& files : from.sent) {
            if (captures > 0 && !saw(site.state.absorbed, files.front().file)) {
                batch.insert(batch.end(), files.begin(), files.end());
                --captures;
            }
        }
        if (!batch.empty()) {
            fold(site, batch);
        }
    }

    /// All that ``from`` holds goes to ``site``, after its own work.
    void receive_snapshot(Site& site, Site& from)
    {
        if (&site == &from) {
            return;
        }
        send(site);
        site.fold_state(state_in(test::snapshot_of(from.storage, from.state, db::library_uid(from.db))));
        check_nothing_done(site);
    }

    void check_same_rows(Site& site)
    {
        const auto mine = all_rows(site.db);
        const auto first = all_rows(sites[0].db);
        REQUIRE(mine.size() == first.size());
        for (const auto& [id, row] : mine) {
            REQUIRE(first.contains(id));
            for (const auto& [field, value] : row.items()) {
                INFO(id.table << " " << id.key << " " << field << ": " << value << " and " << first.at(id).at(field));
                CHECK(sync::same_value(id, field, value, first.at(id).at(field)));
            }
        }
    }

    std::string number() { return std::to_string(dice_.below(100)); }

    std::optional<std::int64_t> any_id(db::Database& db, std::string_view table)
    {
        auto keys = db::record_keys(db, table);
        std::ranges::sort(keys);
        return keys.empty() ? std::nullopt : db::record_id(db, table, dice_.of(keys));
    }

    std::optional<std::string> any_key(db::Database& db, std::string_view table)
    {
        auto keys = db::record_keys(db, table);
        std::ranges::sort(keys);
        return keys.empty() ? std::nullopt : std::optional(dice_.of(keys));
    }

    /// The row ``id`` of ``table``, which the schema's trigger named, named by
    /// the seed. The key of an entry in it holds that name, so what is in it is
    /// marked again.
    void name(db::Database& db, const std::string& table, std::int64_t id)
    {
        db.exec("UPDATE " + table + " SET uid = '" + edits_.uid() + "' WHERE id = " + std::to_string(id));
        for (const auto& ref : db::k_sync_references) {
            if (ref.target == table && ref.in == db::RefIn::Column) {
                const std::string field(ref.field);
                db.exec("UPDATE " + std::string(ref.table) + " SET " + field + " = " + field + " WHERE " + field + " = "
                        + std::to_string(id));
            }
        }
    }

    /// ``outputs`` with one more, one renamed or one less.
    void change_outputs(std::vector<model::OutputConfig>& outputs)
    {
        if (outputs.empty() || dice_.one_in(3)) {
            model::OutputConfig made;
            made.id = edits_.uid();
            made.name = "Output " + number();
            outputs.push_back(std::move(made));
        } else if (dice_.one_in(2)) {
            dice_.of(outputs).name = "Output " + number();
        } else {
            outputs.erase(outputs.begin());
        }
    }

    /// One record of each table made, sent, then deleted, on ``site``: what
    /// every seed does, whatever its dice choose after.
    void make_and_delete_one_of_each(Site& site)
    {
        auto& db = site.db;
        db::SongRepository songs(db);
        db::BibleRepository bibles(db);
        db::ServiceRepository services(db);
        db::TimerRepository timers(db);
        db::FreeformRepository freeform(db);
        db::WebPageRepository pages(db);
        db::MediaRepository files(db);
        db::StyleProfileRepository profiles(db);
        db::FontRepository fonts(db);
        db::ConfigRepository config(db);
        db::SignageRepository signage(db);
        const auto made = [&](const std::string& table, std::int64_t id) {
            name(db, table, id);
            return id;
        };

        model::Song new_song;
        new_song.title = "Made";
        const auto song = made("songs", songs.insert(new_song));
        const auto bible = made("bibles", bibles.import_bible("Made", "", {{{}, 0, "John", 11, 35, "Jesus wept."}}));
        const auto service = made("services", services.create_service("Made"));
        const auto item = made("service_items", services.add_item(service, "song", {{"title", "Made"}}));
        model::Timer new_timer;
        new_timer.name = "Made";
        const auto timer = made("timers", timers.create(new_timer));
        const auto documents = made("freeform_folders", freeform.folders().create("Made"));
        model::FreeformItem document;
        document.name = "Made";
        document.folder_id = documents;
        static_cast<void>(freeform.create_item(document, edits_.uid()));
        const auto web = made("web_folders", pages.folders().create("Made"));
        model::WebPage page;
        page.name = "Made";
        page.url = "https://example.com";
        page.folder_id = web;
        made("web_pages", pages.create_item(page));
        std::map<db::MediaKind, std::int64_t> media;
        for (const auto& [kind, table] : {std::pair(db::MediaKind::Image, "image_folders"),
                                          std::pair(db::MediaKind::Video, "video_folders"),
                                          std::pair(db::MediaKind::Audio, "audio_folders")}) {
            media[kind] = made(table, files.folders(kind).create("Made"));
            files.upsert_file(kind, "made.bin", "Made");
            files.move_filename_to_folder(kind, "made.bin", media[kind]);
        }
        const auto profile = made("style_profiles", profiles.create("Made", json::object()));
        fonts.add(db::LibraryFont{"made.ttf", "Made Regular", "Made", "Regular"});
        config.set_setting("setting_made", json("Made"));
        const auto outputs = config.load_outputs();
        model::OutputConfig output;
        output.id = edits_.uid();
        output.name = "Made";
        auto one_more = outputs;
        one_more.push_back(output);
        config.save_outputs(one_more);
        model::SignageProgram new_program;
        new_program.name = "Made";
        const auto program = made("signage_programs", signage.create_program(new_program).id);
        output.id = edits_.uid();
        signage.save_outputs(program, {output});
        model::SignageEntry entry;
        entry.item_type = "image";
        entry.data = model::image_item_data("p0.png", "Made");
        made("signage_entries", signage.add_entry(program, entry).id);
        const std::string machine = "machine-made";
        static_cast<void>(signage.record_machine(model::SignageMachine{machine, "Made", {}, "2026-01-01T09:00:00"}));
        signage.save_machine_destination(machine, json{{"id", "left"}, {"name", "Made"}});
        signage.set_routes(program, machine, {{"left", output.id}});
        signage.set_source(program, machine, "camera", json::object());
        signage.add_send(
            db::SignageSendRow{edits_.uid(), machine, "2026-01-01T09:00:00", site.machine, "sealed", "{}"});
        send(site);

        // What is under one goes with it.
        CHECK(songs.remove(song));
        CHECK(bibles.remove(bible));
        CHECK(services.remove_item(item));
        CHECK(services.delete_service(service));
        CHECK(timers.remove(timer));
        static_cast<void>(freeform.delete_folder_tree(documents));
        static_cast<void>(pages.delete_folder_tree(web));
        for (const auto& [kind, folder] : media) {
            test::delete_media_folder(db, site.media.path, kind, folder);
        }
        CHECK(profiles.remove(profile));
        CHECK(fonts.remove("made.ttf"));
        config.save_outputs(outputs);
        CHECK(signage.delete_program(program));
        signage.forget_machine(machine);
        send(site);
    }

    /// An edit of what ``RandomEdits`` leaves alone, as the app makes it.
    void edit_more(Site& site, int kind)
    {
        auto& db = site.db;
        db::SignageRepository signage(db);
        db::ConfigRepository config(db);
        db::StyleProfileRepository profiles(db);
        const auto program = any_id(db, "signage_programs");
        const auto machine = any_key(db, "signage_machines");
        switch (kind) {
        case 0: {
            json data = {{"songs", json::object()}, {"song_verse_orders", json::object()}};
            for (int i = 0; i < 2; ++i) {
                if (const auto song = any_id(db, "songs")) {
                    data[i == 0 ? "songs" : "song_verse_orders"][std::to_string(*song)] = {{"main", number()}};
                }
            }
            const auto profile = any_id(db, "style_profiles");
            if (!profile || dice_.one_in(3)) {
                name(db, "style_profiles", profiles.create("Profile " + number(), data));
            } else {
                profiles.save_data(*profile, data);
            }
            break;
        }
        case 1:
            if (const auto profile = any_id(db, "style_profiles")) {
                dice_.one_in(3) ? static_cast<void>(profiles.remove(*profile))
                                : config.set_setting(db::k_active_profile_setting, json(*profile));
            }
            break;
        case 2: {
            const auto key = "setting_" + std::to_string(dice_.below(3));
            config.set_setting(key, json(number()));
            break;
        }
        case 3: {
            auto outputs = config.load_outputs();
            change_outputs(outputs);
            config.save_outputs(outputs);
            break;
        }
        case 4: {
            db::FontRepository fonts(db);
            const auto font = "font" + std::to_string(dice_.below(3)) + ".ttf";
            if (!fonts.remove(font)) {
                fonts.add(db::LibraryFont{font, "Lato " + number(), "Lato", "Regular"});
            }
            break;
        }
        case 5:
        case 6: {
            const auto media = kind == 5 ? db::MediaKind::Video : db::MediaKind::Audio;
            const std::string tables = kind == 5 ? "video" : "audio";
            db::MediaRepository files(db);
            auto file = any_key(db, tables + "_files").value_or("");
            const auto folder = any_id(db, tables + "_folders");
            if (file.empty() || dice_.one_in(4)) {
                file = edits_.uid() + ".bin";
                files.upsert_file(media, file, "File " + number());
            }
            switch (dice_.below(6)) {
            case 0: files.set_display_name(media, file, "File " + number()); break;
            case 1:
                files.unlink_filename_from_folders(media, file);
                static_cast<void>(files.remove_file(media, file));
                break;
            case 2:
                if (folder) {
                    test::delete_media_folder(db, site.media.path, media, *folder);
                }
                break;
            case 3: name(db, tables + "_folders", files.folders(media).create("Folder " + number(), folder)); break;
            default: files.move_filename_to_folder(media, file, folder); break;
            }
            break;
        }
        case 7: {
            // A row whose actions play another or clear a stack, an image row, or one with none.
            db::ServiceRepository services(db);
            const auto service = any_id(db, "services");
            if (!service) {
                break;
            }
            auto rows = services.list_items(*service);
            const auto picture = any_key(db, "image_files");
            if (rows.empty() || (picture && dice_.one_in(3))) {
                name(db, "service_items",
                     services.add_item(*service, "image", model::image_item_data(picture.value_or("none"), "Image")));
                break;
            }
            auto& row = dice_.of(rows);
            const auto& other = dice_.of(rows);
            std::vector<model::Action> actions;
            if (dice_.one_in(3)) {
                actions.emplace_back(model::ClearAction{"main"});
            }
            if (row.item_id != other.item_id) {
                actions.insert(actions.end(), dice_.one_in(4) ? 2U : 1U, model::PlayAction{*other.item_id});
            }
            if (dice_.one_in(3)) {
                actions.emplace_back(model::TimerAction{model::TimerWork::Start, std::string(32, 'a')});
            }
            if (dice_.one_in(3)) {
                actions.emplace_back(
                    model::DisplayAction{.of = model::DisplayAction::Of::Output, .id = "out-main"});
                actions.emplace_back(model::MessageAction{"Please stand"}).header_only = true;
                actions.emplace_back(model::MediaAction{model::MediaWork::Skip, "main", -10});
                actions.emplace_back(
                    model::MixerAction{model::MixerAction::Work::Level, model::MixerAction::Of::Stack, "main", -12.5});
                actions.emplace_back(model::OutputAction{model::OutputWork::HideStack, "main", "out-main"});
            }
            model::set_actions(row, actions);
            services.replace_item_data(*row.item_id, row.data);
            break;
        }
        case 8:
            if (program && dice_.one_in(3)) {
                static_cast<void>(signage.delete_program(*program));
            } else if (program && dice_.one_in(2)) {
                signage.rename_program(*program, "Program " + number());
            } else {
                model::SignageProgram made;
                made.name = "Program " + number();
                name(db, "signage_programs", signage.create_program(made).id);
            }
            break;
        case 9:
            if (program) {
                auto outputs = signage.load_outputs(*program);
                change_outputs(outputs);
                signage.save_outputs(*program, outputs);
            }
            break;
        case 10:
            if (program) {
                const auto entries = signage.list_entries(*program);
                if (entries.empty() || dice_.one_in(2)) {
                    model::SignageEntry entry;
                    entry.item_type = "image";
                    entry.data = model::image_item_data("p" + std::to_string(dice_.below(4)) + ".png", "Image");
                    name(db, "signage_entries", signage.add_entry(*program, entry).id);
                } else if (dice_.one_in(2)) {
                    static_cast<void>(signage.remove_entry(dice_.of(entries).id));
                } else {
                    signage.set_entry_speed(dice_.of(entries).id, static_cast<std::int64_t>(dice_.below(9000)));
                }
            }
            break;
        case 11: {
            const auto id = "machine-" + std::to_string(dice_.below(2));
            if (dice_.one_in(5)) {
                signage.forget_machine(id);
            } else {
                static_cast<void>(
                    signage.record_machine(model::SignageMachine{id, "Machine " + number(), {}, "2026-01-01T09:00:00"}));
                signage.save_machine_destination(id, json{{"id", "left"}, {"name", "Screen " + number()}});
            }
            break;
        }
        case 12:
            if (program && machine) {
                auto outputs = signage.load_outputs(*program);
                if (outputs.empty()) {
                    change_outputs(outputs);
                    signage.save_outputs(*program, outputs);
                }
                std::map<std::string, std::string> routes;
                if (!dice_.one_in(4)) {
                    routes["left"] = dice_.of(outputs).id;
                }
                signage.set_routes(*program, *machine, routes);
                signage.set_source(*program, *machine, "camera", dice_.one_in(3) ? json() : json{{"zoom", number()}});
            }
            break;
        case 13:
            if (const auto timer = any_id(db, "timers")) {
                static_cast<void>(db::TimerRepository(db).remove(*timer));
            }
            break;
        default:
            signage.add_send(db::SignageSendRow{edits_.uid(), "machine-0",
                                                "2026-01-01T09:00:" + std::to_string(10 + dice_.below(50)), site.machine,
                                                "sealed " + number(), "{}"});
            break;
        }
    }

    test::Dice dice_;
    test::RandomEdits edits_;
};

}  // namespace

TEST_CASE("A library nobody touched has nothing to send, and what a user did is shown as they left it",
          "[db][sync][laws]")
{
    std::set<std::string> tables;
    for (const auto table : db::record_tables_in_order()) {
        tables.emplace(table);
    }
    tables.erase("library_meta");  // Written once.
    const int first = test::env_number("SEVENTHSLIDE_SEED", 0);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 8);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        World world(static_cast<unsigned>(seed));
        for (int i = 0; i < 150; ++i) {
            world.step();
        }
        world.settle();
        CHECK(world.written == tables);
        world.deleted.insert("app_settings");  // Never deleted.
        CHECK(world.deleted == tables);
    }
}

TEST_CASE("The rules, the projection and capture name no table: db's lists say what each table is", "[sync][laws]")
{
    for (const auto* file : {"capture.cpp", "copies.cpp", "file_changes.cpp", "library_state.cpp", "projection.cpp",
                             "projection_writer.cpp", "replicated_state.cpp", "rows.cpp", "snapshot_file.cpp",
                             "snapshot_state.cpp", "state_rules.cpp"}) {
        INFO(file);
        std::ifstream in(std::string(SEVENTHSLIDE_SYNC_SRC_DIR) + "/" + file);
        const std::string source{std::istreambuf_iterator<char>(in), {}};
        REQUIRE_FALSE(source.empty());
        for (const auto& table : db::k_sync_tables) {
            INFO(table.table);
            CHECK(source.find("\"" + std::string(table.table) + "\"") == std::string::npos);
        }
    }
}
