// What the app's list models answer for a row, and which rows they say changed.
// The web remote sends what LineMapModel and ServiceItemModel answer, so a
// wrong role is wrong in two places.

#include <catch2/catch_test_macros.hpp>

#include "memory_rundown_rows.hpp"
#include "row_signals.hpp"
#include "session_facade_fixture.hpp"

#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/sync/changed.hpp>

#include <QAbstractItemModel>
#include <QList>
#include <QSignalSpy>
#include <QString>

#include <string>
#include <vector>

using seventhslide::app::LineMapModel;
using seventhslide::test::cell;
using seventhslide::test::facade::demo_song;
using seventhslide::test::facade::MainFacade;
using seventhslide::test::memory_rows;
using seventhslide::test::new_stack;
using seventhslide::test::role_values;

namespace {

ServiceItem make_song_item(std::string title)
{
    return seventhslide::test::facade::make_song_item(std::move(title), "[V1]\nOne\nTwo");
}

ServiceItem make_divider(std::string title)
{
    return {.item_type = "divider", .data = {{"title", std::move(title)}}};
}

/// Open ``items`` as service 1 of the library show; the rundown's list of them.
ServiceItemModel* open_rows(SessionFacade& facade, std::vector<ServiceItem> items)
{
    auto* rundown = facade.library_show().rundown();
    rundown->open_rundown(1, memory_rows(std::move(items)));
    return rundown->items();
}

} // namespace

// --- LineMapModel --------------------------------------------------------

TEST_CASE("LineMapModel: a slide step announces every row's flags", "[app][line_map]")
{
    MainFacade facade;
    facade.library_show().live()->play_song(demo_song());

    auto* map = facade.library_show().program()->lines();
    QSignalSpy changes(map, &QAbstractItemModel::dataChanged);
    REQUIRE(facade.library_show().program()->nextSlide());
    REQUIRE_FALSE(changes.isEmpty());
    CHECK(changes.front().at(0).toModelIndex().row() == 0);
    CHECK(changes.front().at(1).toModelIndex().row() == map->rowCount() - 1);
    CHECK(changes.front().at(2).value<QList<int>>()
          == QList<int>{LineMapModel::IsCurrentRole, LineMapModel::IsVisibleRole, LineMapModel::IsNextRole,
                        LineMapModel::CurrentStepRole});
}

TEST_CASE("LineMapModel: a reload of the same lines keeps the list where it is", "[app][line_map]")
{
    MemoryFacade facade;
    Song song{.id = 1, .title = "Long", .lyrics = "[V1]\nOne\nTwo\nThree\n", .verse_order = "v1"};
    facade.library_show().live()->play_song(song);
    auto* map = facade.library_show().program()->lines();
    REQUIRE(map->rowCount() > 0);

    QSignalSpy resets(map, &QAbstractItemModel::modelReset);
    QSignalSpy changes(map, &QAbstractItemModel::dataChanged);
    // Twice: the second is compared with what the first left.
    facade.reload_after_sync({});
    facade.reload_after_sync({});
    CHECK(resets.isEmpty());
    CHECK(changes.size() >= 2);

    song.lyrics = "[V1]\nOther\nWords\n";
    facade.library_show().live()->play_song(song);
    CHECK(resets.size() == 1);
}

TEST_CASE("LineMapModel: the current line, the others on its slide and the next change are marked",
          "[app][line_map]")
{
    MainFacade facade;
    auto song = demo_song();
    song.lyrics += "\n\nPraise Him again\nAmen";
    facade.library_show().live()->play_song(std::move(song));
    // Three verses of two rows, a slide each: "[V1]" reads as a chord, and Main
    // shows none.
    const auto* map = facade.library_show().program()->lines();
    const auto marks = [map](int role) { return role_values<std::vector<bool>>(*map, role); };
    CHECK(marks(LineMapModel::IsCurrentRole) == std::vector<bool>{true, false, false, false, false, false});
    CHECK(marks(LineMapModel::IsVisibleRole) == std::vector<bool>{false, true, false, false, false, false});
    CHECK(marks(LineMapModel::IsNextRole) == std::vector<bool>{false, false, true, false, false, false});

    REQUIRE(facade.library_show().program()->nextSlide());
    CHECK(marks(LineMapModel::IsCurrentRole) == std::vector<bool>{false, false, true, false, false, false});
    CHECK(marks(LineMapModel::IsVisibleRole) == std::vector<bool>{false, false, false, true, false, false});
    CHECK(marks(LineMapModel::IsNextRole) == std::vector<bool>{false, false, false, false, true, false});

    // Nothing comes after the last slide.
    REQUIRE(facade.library_show().program()->nextSlide());
    CHECK(marks(LineMapModel::IsNextRole) == std::vector<bool>(6, false));
}

TEST_CASE("LineMapModel: a section starts at each verse-order entry's first line", "[app][line_map]")
{
    MainFacade facade;

    // The chorus sung twice running is two sections, though its lines and
    // label are the same both times.
    Song song{.title = "Sections",
              .lyrics = "---[Verse:1]---\nA\nB\n\n---[Chorus:1]---\nC\nD\n\n---[Verse:2]---\nE\nF",
              .verse_order = "v1 c1 c1 v2"};
    facade.library_show().live()->play_song(std::move(song));
    const auto* map = facade.library_show().program()->lines();
    CHECK(role_values<std::vector<bool>>(*map, LineMapModel::SectionStartRole)
          == std::vector<bool>{true, false, true, false, true, false, true, false});
    CHECK(role_values(*map, LineMapModel::SectionRole)
          == QStringList{"v1", "", "c1", "", "c1", "", "v2", ""});
}

TEST_CASE("LineMapModel: a line split into parts stays in its section", "[app][line_map]")
{
    MainFacade facade;

    // Far too long for one slide: its parts are rows of their own, labelled
    // apart ("v1 (1/3)"), but they are still verse 1.
    std::string longest;
    for (int i = 0; i < 400; ++i) {
        longest += "word ";
    }
    Song song{.title = "Split",
              .lyrics = "---[Verse:1]---\nFirst\n" + longest + "\nLast\n\n---[Verse:2]---\nAfter",
              .verse_order = "v1 v2"};
    facade.library_show().live()->play_song(std::move(song));
    auto* map = facade.library_show().program()->lines();
    const int rows = map->rowCount();
    REQUIRE(rows > 4);

    CHECK(role_values<QList<bool>>(*map, LineMapModel::SectionStartRole).count(true) == 2);
    CHECK(cell(*map, 0, LineMapModel::SectionStartRole).toBool());
    CHECK(cell(*map, rows - 1, LineMapModel::SectionStartRole).toBool());

    // A label over five characters is cut to three and two dots, so the
    // label gutter cannot widen.
    CHECK(cell(*map, 0, LineMapModel::LabelRole).toString() == QStringLiteral("v1"));
    CHECK(cell(*map, 1, LineMapModel::LabelRole).toString() == QStringLiteral("v1 .."));
}

TEST_CASE("LineMapModel: rows show markup as text, never as raw tags or entities", "[app][line_map]")
{
    MainFacade facade;

    const Song song{.title = "Rock & Roll",
                    .lyrics = "---[Verse:1]---\n<b>I</b> <3 you\nsay &lt;b> & a < b",
                    .verse_order = "t1 v1"};
    facade.library_show().live()->play_song(song);

    auto* map = facade.library_show().program()->lines();
    const auto text = role_values(*map, LineMapModel::TextRole);
    const auto rich = role_values(*map, LineMapModel::RichTextRole);
    INFO(text.join(QStringLiteral(" | ")).toStdString());
    REQUIRE(text.contains(QStringLiteral("Rock & Roll")));
    REQUIRE(text.contains(QStringLiteral("I <3 you")));
    REQUIRE(text.contains(QStringLiteral("say <b> & a < b")));
    // StyledText gets escaped text with only its real formatting.
    REQUIRE(rich.contains(QStringLiteral("Rock &amp; Roll")));
    REQUIRE(rich.contains(QStringLiteral("<b>I</b> &lt;3 you")));
    REQUIRE(rich.contains(QStringLiteral("say &lt;b&gt; &amp; a &lt; b")));
}

TEST_CASE("LineMapModel: image mode numbers the playlist", "[app][line_map]")
{
    MemoryFacade facade;

    using seventhslide::db::MediaKind;
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "one.png", "One");
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "two.png", "Two");
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, "three.png", "Three");
    const auto folder = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, "one.png");
    (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, "two.png");
    (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, "three.png");
    facade.refresh_library();

    REQUIRE(facade.library_show().live()->playImageFolder(static_cast<qint64>(folder), 1));
    REQUIRE(facade.library_show().program()->imageMode());

    const auto* map = facade.library_show().program()->lines();
    // Text is the filename; the label is a 1-based position, not a verse code.
    CHECK(role_values(*map, LineMapModel::TextRole) == QStringList{"one.png", "two.png", "three.png"});
    CHECK(role_values(*map, LineMapModel::LabelRole) == QStringList{"1", "2", "3"});
    // Current follows the playlist index.
    CHECK(role_values(*map, LineMapModel::IsCurrentRole) == QStringList{"false", "true", "false"});
    // Pictures are numbered, not grouped, and one is on screen at a time: none
    // is "also visible" or next.
    for (const int role : {LineMapModel::SectionStartRole, LineMapModel::IsVisibleRole, LineMapModel::IsNextRole}) {
        INFO("role " << role);
        CHECK(role_values(*map, role) == QStringList{"false", "false", "false"});
    }
}

// --- ServiceItemModel ----------------------------------------------------

TEST_CASE("ServiceItemModel: a take re-reads only what follows the stacks, an edit only its row, "
          "another rundown resets",
          "[app][service_items]")
{
    MainFacade facade;
    const auto rundown = [](const char* second) {
        std::vector<ServiceItem> items;
        for (const char* title : {"First", second, "Third"}) {
            items.push_back(make_song_item(title));
            items.back().item_id = static_cast<std::int64_t>(items.size()) + 10;
        }
        return items;
    };
    auto* model = open_rows(facade, rundown("Second"));
    REQUIRE(model->rowCount() == 3);

    struct Change {
        int first;
        int last;
        QList<int> roles;
    };
    std::vector<Change> changes;
    QSignalSpy resets(model, &QAbstractItemModel::modelReset);
    QObject::connect(model, &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex& top, const QModelIndex& bottom, const QList<int>& roles) {
                         changes.push_back({top.row(), bottom.row(), roles});
                     });

    // A take: no row's own content changed.
    REQUIRE(facade.library_show().live()->selectServiceItem(1));
    REQUIRE(changes.size() == 1);
    CHECK(changes.front().first == 0);
    CHECK(changes.front().last == 2);
    CHECK(changes.front().roles
          == QList<int>{ServiceItemModel::SelectedRole, ServiceItemModel::CuedRole,
                        ServiceItemModel::StackIconRole, ServiceItemModel::HasActionsRole});
    CHECK(cell(*model, 1, ServiceItemModel::SelectedRole).toBool());

    // The same rows with the middle one retitled: that row is read again in
    // full, the others for the stacks alone.
    changes.clear();
    open_rows(facade, rundown("Second, again"));
    CHECK(resets.count() == 0);
    std::vector<int> full;
    for (const auto& change : changes) {
        if (change.roles.isEmpty()) {
            for (int row = change.first; row <= change.last; ++row) {
                full.push_back(row);
            }
        }
    }
    CHECK(full == std::vector<int>{1});
    CHECK(cell(*model, 1, ServiceItemModel::TitleRole).toString() == QStringLiteral("Second, again"));

    // Another rundown's rows reset the list. A reset rebuilds every delegate
    // and can jump the operator's scroll position, so it is kept for that.
    auto other = make_song_item("Other");
    other.item_id = 21;
    facade.library_show().rundown()->open_rundown(2, memory_rows({other}));
    CHECK(resets.count() == 1);
    CHECK(model->rowCount() == 1);
}

TEST_CASE("ServiceItemModel: a row's icon is its pinned stack's, and without one its type's",
          "[app][service_items]")
{
    MemoryFacade facade;
    const QString lobby = new_stack(facade, "Lobby", "info");
    const QString lower = new_stack(facade, "Lower Third", "titles");
    ServiceItem pinned = make_song_item("Pinned");
    pinned.data["stack_id"] = lower.toStdString();
    // Its stack is gone: it plays, and is shown, where its type does.
    ServiceItem orphan = make_song_item("Orphan");
    orphan.data["stack_id"] = "deleted-stack-id";

    const auto* model = open_rows(facade, {make_song_item("Unpinned"), pinned, orphan});
    const auto icons = [model] { return role_values(*model, ServiceItemModel::StackIconRole); };
    CHECK(role_values(*model, ServiceItemModel::StackIdRole) == QStringList{"", lower, "deleted-stack-id"});
    CHECK(icons() == QStringList{"display", "titles", "display"});

    // The stack armed is for what is played from the library, not for rows.
    facade.library_show().stacks()->armSendTo(lobby);
    CHECK(icons() == QStringList{"display", "titles", "display"});
    CHECK(facade.library_show().live()->resolvePlannedStack(QStringLiteral("song")) == QStringLiteral("main"));

    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("song"), lobby).isEmpty());
    CHECK(icons() == QStringList{"info", "titles", "info"});
}

TEST_CASE("ServiceItemModel: a row with actions says so", "[app][service_items]")
{
    MainFacade facade;

    ServiceItem hymn = make_song_item("Hymn");
    hymn.item_id = 1;
    seventhslide::model::set_actions(hymn, {seventhslide::model::PlayAction{2}});
    const ServiceItem welcome{.item_id = 2, .item_type = "divider", .data = {{"title", "Welcome"}}};
    // The stack it clears is gone.
    ServiceItem idle = welcome;
    idle.item_id = 3;
    seventhslide::model::set_actions(idle, {seventhslide::model::ClearAction{"gone"}});
    const auto* model = open_rows(facade, {hymn, welcome, idle});
    CHECK(role_values(*model, ServiceItemModel::HasActionsRole) == QStringList{"true", "false", "false"});
}

TEST_CASE("ServiceItemModel: display numbers skip dividers", "[app][service_items]")
{
    // Dividers are section headers, so they take no number and must not
    // consume one - the rundown's visible numbering has to stay 1..n.
    MainFacade facade;

    const auto* model = open_rows(facade, {make_divider("Welcome"), make_song_item("One"), make_song_item("Two"),
                                           make_divider("Message"), make_song_item("Three")});
    CHECK(role_values(*model, ServiceItemModel::DisplayNumberRole) == QStringList{"0", "1", "2", "0", "3"});
}
