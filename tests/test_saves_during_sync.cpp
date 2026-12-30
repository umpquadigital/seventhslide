// A save made while a sync writes the library waits for it, and keeps what
// the sync wrote: each case has another connection change one thing of a
// record while the window saves another.

#include "session_facade_fixture.hpp"

#include "db_test_helpers.hpp"
#include "machine_destinations.hpp"
#include "other_write.hpp"
#include "profile_controller.hpp"
#include "rundown_adds.hpp"
#include "schedule_controller.hpp"
#include "session_remote_bridge.hpp"
#include "signage_machines_controller.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>

#include <QSignalSpy>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace seventhslide::test::facade;
using namespace seventhslide::test::rundown_adds;
using seventhslide::db::SignageRepository;
using seventhslide::model::OutputAction;
using seventhslide::remote::Command;
using seventhslide::test::insert_song;
using seventhslide::test::record_uid;

namespace {

const auto k_lyrics = QStringLiteral("---[Verse:1]---\nAmazing grace");

struct SyncedLibrary : InOwnFolder<LibrariesFacade> {
    seventhslide::db::Database& db = *open_library().database();

    /// ``save`` while a sync that does ``sql`` is under way: it begins before
    /// the sync's changes are there, and ends after them.
    void save_during(const std::string& sql, const std::function<QString()>& save)
    {
        INFO(sql);
        const std::filesystem::path folder = libraries()->active_library_path().toStdString();
        seventhslide::test::OtherWrite sync(seventhslide::library::database_file(folder), sql);
        sync.end_after(std::chrono::milliseconds(500));
        const auto error = save();
        INFO(error.toStdString());
        REQUIRE(error.isEmpty());
    }

    /// ``command`` as another program sends it.
    QString send(Command command, const nlohmann::json& args)
    {
        seventhslide::app::SessionRemoteBridge bridge(*this);
        seventhslide::remote::View view;
        const auto result = bridge.invoke(command, args, view);
        return result.ok ? QString() : QString::fromStdString(result.error);
    }
};

}  // namespace

TEST_CASE_METHOD(SyncedLibrary, "A song saved while a sync changes it keeps both changes", "[app][library]")
{
    const auto id = insert_song(*this, "Amazing Grace", k_lyrics.toStdString());
    const auto song = [&] { return song_repo()->get(id).value(); };

    save_during("UPDATE songs SET copyright = 'Public domain'", [&] {
        return library()->updateSong(id, QStringLiteral("Grace"), k_lyrics, QStringLiteral("v1"),
                                     {{QStringLiteral("comments"), QStringLiteral("Slowly")}});
    });
    CHECK(song().title == "Grace");
    CHECK(song().comments == "Slowly");
    CHECK(song().copyright == "Public domain");

    // Another program sends the title alone: the words are the sync's.
    save_during("UPDATE songs SET lyrics = '---[Verse:1]---\nHow sweet the sound'", [&] {
        return send(Command::SongUpdate, {{"song", record_uid(db, "songs", id)}, {"title", "Amazing Grace"}});
    });
    CHECK(song().title == "Amazing Grace");
    CHECK(song().lyrics == "---[Verse:1]---\nHow sweet the sound");
}

TEST_CASE_METHOD(SyncedLibrary, "A service's song saved while a sync changes it keeps both changes", "[app][library]")
{
    REQUIRE(library()->createService(QStringLiteral("Sunday")) > 0);
    auto& rundown = *library_show().rundown();
    REQUIRE(add_song(rundown, insert_song(*this, "Amazing Grace", k_lyrics.toStdString())));
    const auto id = library_show().session().service_items().front().item_id.value();
    const auto text = [&](const char* key) {
        return seventhslide::json::str_or(library_show().session().service_items().front().data, key);
    };

    save_during("UPDATE service_items SET data = json_set(data, '$.copyright', 'Public domain')", [&] {
        return rundown.updateSongItem(id, QStringLiteral("Grace"), k_lyrics, QStringLiteral("v1"));
    });
    CHECK(text("title") == "Grace");
    CHECK(text("copyright") == "Public domain");

    save_during("UPDATE service_items SET data = json_set(data, '$.title', 'Amazing Grace')", [&] {
        return send(Command::RundownUpdateSong,
                    {{"item", record_uid(db, "service_items", id)}, {"lyrics", "---[Verse:1]---\nHow sweet"}});
    });
    CHECK(text("title") == "Amazing Grace");
    CHECK(text("lyrics") == "---[Verse:1]---\nHow sweet");
}

TEST_CASE_METHOD(SyncedLibrary, "A web page another program changes keeps what a sync changed of it", "[app][library]")
{
    const auto id = seventhslide::test::save_page(*this, QStringLiteral("https://example.org/"),
                                                  {{QStringLiteral("name"), QStringLiteral("Weather")}});
    save_during("UPDATE web_pages SET url = 'https://example.org/today'", [&] {
        return send(Command::WebPageUpdate, {{"page", record_uid(db, "web_pages", id)}, {"name", "Forecast"}});
    });
    const auto page = webLibrary()->page(id);
    CHECK(page.value(QStringLiteral("name")) == QStringLiteral("Forecast"));
    CHECK(page.value(QStringLiteral("url")) == QStringLiteral("https://example.org/today"));
}

TEST_CASE_METHOD(SyncedLibrary, "Slides saved while a sync changes their item keep what it changed", "[app][freeform]")
{
    const auto id = freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(id > 0);
    auto doc = freeformLibrary()->load_freeform_document(id).value();
    doc.name = "Welcome all";

    SECTION("a library item")
    {
        save_during("UPDATE freeform_items SET tags = '[\"sunday\"]'",
                    [&] { return freeformLibrary()->commit_freeform_document(id, doc); });
        const auto item = freeform_repo()->get_item(id).value();
        CHECK(item.name == "Welcome all");
        CHECK(item.tags == std::vector<std::string>{"sunday"});
    }
    SECTION("a signage program's entry")
    {
        const auto program =
            programs()->createProgram(QStringLiteral("Lobby")).value(QStringLiteral("id")).toLongLong();
        REQUIRE(openProgram(program).isEmpty());
        REQUIRE(add_freeform(*other_show()->rundown(), id));
        const auto entry = [&] { return SignageRepository(db).list_entries(program).front(); };
        save_during("UPDATE signage_entries SET data = json_set(data, '$.stack_id', 'theirs')",
                    [&] { return other_show()->schedule()->commit_freeform_document(entry().id, doc); });
        CHECK(entry().data.value("name", "") == "Welcome all");
        CHECK(entry().data.value("stack_id", "") == "theirs");
    }
}

TEST_CASE_METHOD(SyncedLibrary, "A machine's destination changed while a sync changes another keeps both changes",
                 "[app][signage]")
{
    seventhslide::model::SignageMachine lobby;
    lobby.machine_id = "lobby";
    lobby.name = "Lobby screen";
    lobby.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(SignageRepository(db).record_machine(lobby));
    signageMachines()->refresh();
    auto& editor = *signageMachines()->destinationEditor();
    const auto machine = QStringLiteral("lobby");
    editor.setMachine(machine);
    const auto added = [&] {
        return editor.add(machine, QStringLiteral("ndi")).value(QStringLiteral("id")).toString();
    };
    const auto first = added();
    const auto second = added();
    REQUIRE_FALSE(second.isEmpty());

    const QSignalSpy told(&editor, &seventhslide::app::DestinationEditor::changed);
    save_during("UPDATE signage_destinations SET data = json_set(data, '$.name', 'Foyer') WHERE destination = '"
                    + second.toStdString() + "'",
                [&] { return editor.setName(first, QStringLiteral("Hall")); });
    CHECK(told.count() == 1);
    const auto kept = SignageRepository(db).load_machine_destinations("lobby");
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].value("name", "") == "Hall");
    CHECK(kept[1].value("name", "") == "Foyer");
}

TEST_CASE_METHOD(SyncedLibrary, "A look profile copied or deleted while a sync changes the profiles keeps its changes",
                 "[app][theme]")
{
    REQUIRE(profiles()->createProfile(QStringLiteral("Easter")).isEmpty());
    const auto in_use = profiles()->activeProfileId();
    const auto easter = profiles()->styleProfiles().back().toMap().value(QStringLiteral("id")).toLongLong();
    REQUIRE(easter != in_use);

    SECTION("the one in use is copied")
    {
        // What is live is not in the profile yet.
        const auto song = std::to_string(insert_song(*this, "Amazing Grace", k_lyrics.toStdString()));
        save_during("UPDATE style_profiles SET data = json_set(data, '$.outputs.theirs', json('{}')) WHERE id = "
                        + std::to_string(in_use),
                    [&] { return profiles()->duplicateProfile(in_use); });
        CHECK(profiles()->styleProfiles().size() == 3);
        CHECK(open_library().profile_repository()->get(in_use)->data.at("outputs").contains("theirs"));
        const auto copy = profiles()->styleProfiles().back().toMap().value(QStringLiteral("id")).toLongLong();
        CHECK(open_library().profile_repository()->get(copy)->data.at("song_verse_orders").contains(song));
    }
    SECTION("the one the sync puts in use is deleted")
    {
        const QSignalSpy switched(profiles(), &seventhslide::app::ProfileController::profileSwitched);
        save_during("UPDATE app_settings SET value = '" + std::to_string(easter) + "' WHERE key = 'active_profile_id'",
                    [&] { return profiles()->deleteProfile(easter); });
        CHECK(switched.count() == 1);
        CHECK(profiles()->styleProfiles().size() == 1);
        CHECK(profiles()->activeProfileId() == in_use);
    }
}

// These the window holds in memory, and saves whole. What it holds is older
// than the library until the sync's reload.

TEST_CASE_METHOD(SyncedLibrary, "Settings saved while a sync changes others keep both changes", "[app][library]")
{
    const auto name = QStringLiteral("organizationName");
    const auto licence = QStringLiteral("ccliLicenceNumber");
    REQUIRE(updateAppSettings({{name, QStringLiteral("Hope")}}).isEmpty());
    save_during("UPDATE app_settings SET value = '\"Grace\"' WHERE value = '\"Hope\"'",
                [&] { return updateAppSettings({{licence, QStringLiteral("12345")}}); });
    CHECK(getAppSettings().value(name) == QStringLiteral("Grace"));
    CHECK(getAppSettings().value(licence) == QStringLiteral("12345"));
}

TEST_CASE_METHOD(SyncedLibrary, "A stack renamed while a sync renames another keeps both names", "[app][stacks]")
{
    const auto lobby = seventhslide::test::new_stack(*this, "Lobby");
    auto& stacks = *library_show().stacks();
    save_during("UPDATE app_settings SET value = json_set(value, '$[0].name', 'Slides') WHERE key = 'stacks'",
                [&] { return stacks.renameStack(lobby, QStringLiteral("Foyer")); });
    const auto names = seventhslide::test::values_of(stacks.stacks(), "name");
    CHECK(names.front() == QStringLiteral("Slides"));
    CHECK(names.back() == QStringLiteral("Foyer"));
}

TEST_CASE_METHOD(SyncedLibrary, "An output edited while a sync changes the outputs keeps what it changed",
                 "[app][outputs]")
{
    auto& show = library_show();
    const auto main = QString::fromStdString(show.session().outputs().front().id);
    const auto stored = [&] { return open_library().config()->load_outputs(); };
    const std::string adds_one = "INSERT INTO outputs (order_num, data) "
                                 "SELECT 99, json_set(data, '$.id', 'theirs', '$.name', 'Stage') FROM outputs LIMIT 1";
    const std::string renames_main = "UPDATE outputs SET data = json_set(data, '$.name', 'Hall') WHERE order_num = 0";
    const auto outputs_before = stored().size();

    SECTION("a theme is made")
    {
        QVariantMap made;
        save_during(adds_one, [&] {
            made = show.themes()->create(main, QStringLiteral("song"), QStringLiteral("Evening"));
            return made.value(QStringLiteral("error")).toString();
        });
        REQUIRE(stored().size() == outputs_before + 1);
        CHECK(stored().back().name == "Stage");
        CHECK(stored()[0].song_themes.back().name == "Evening");
        CHECK(show.session().outputs().size() == outputs_before + 1);
    }
    SECTION("its settings are saved")
    {
        save_during(renames_main, [&] {
            return show.outputSettings()
                ->updateOutputSettings(main, {{QStringLiteral("blankBackgrounds"), true}})
                .value(QStringLiteral("error"))
                .toString();
        });
        CHECK(stored()[0].name == "Hall");
        CHECK(stored()[0].blank_backgrounds);
        CHECK(show.session().outputs()[0].name == "Hall");
    }
    SECTION("an item going live turns something off on it")
    {
        save_during(renames_main, [&] {
            show.outputSettings()->work(
                {OutputAction{seventhslide::model::OutputWork::HideContent, "image", main.toStdString()}});
            return QString();
        });
        CHECK(stored()[0].name == "Hall");
        CHECK(stored()[0].disabled_content_types == std::vector<std::string>{"image"});
        CHECK(show.session().outputs()[0].disabled_content_types == std::vector<std::string>{"image"});
        // Nothing is rebuilt for it: the rest waits for the sync's reload.
        CHECK(show.session().outputs()[0].name != "Hall");
    }
    SECTION("another look profile is chosen")
    {
        REQUIRE(profiles()->createProfile(QStringLiteral("Easter")).isEmpty());
        const auto easter = profiles()->styleProfiles().back().toMap().value(QStringLiteral("id")).toLongLong();
        save_during(adds_one, [&] { return profiles()->activateProfile(easter); });
        CHECK(profiles()->activeProfileId() == easter);
        CHECK(stored().size() == outputs_before + 1);
        CHECK(show.session().outputs().size() == outputs_before + 1);
    }
}
