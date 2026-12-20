// Rundown edits change the rundown only. Adding, removing, reordering or
// editing service items must never send anything live, move the operator's
// place, or disturb another stack. Only the edited item itself, when it is the
// one on screen, is re-shown in place with its new content.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "memory_rundown_rows.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/model/content.hpp>

#include <QJSEngine>
#include <QSignalSpy>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using seventhslide::app::ServiceItemModel;
using seventhslide::app::SessionFacade;

namespace {

constexpr const char* k_lyrics =
    "[V1]\nLine one\nLine two\nLine three\n[V2]\nLine four\nLine five\nLine six";

std::int64_t add_library_song(SessionFacade& facade, const char* title)
{
    seventhslide::model::Song song;
    song.title = title;
    song.lyrics = k_lyrics;
    song.verse_order = "v1 v2";
    return facade.song_repo()->insert(song);
}

qint64 item_id_at(SessionFacade& facade, int row)
{
    return facade.library_show().rundown()->items()
        ->data(facade.library_show().rundown()->items()->index(row), ServiceItemModel::ItemIdRole)
        .toLongLong();
}

/// A service with songs Alpha and Beta; Alpha is live at line 2.
struct LiveService {
    // Declared before facade: members are built in declaration order, and the
    // facade's text measurer needs the QGuiApplication to exist already.
    struct QtApp {
        QtApp() { seventhslide::test::ensure_qt_application(); }
    } qt_app;
    SessionFacade facade;
    qint64 alpha_id = -1;
    qint64 beta_id = -1;
    std::int64_t gamma_song = -1;

    LiveService()
    {
        REQUIRE(facade.open_memory_database());
        const auto alpha = add_library_song(facade, "Alpha");
        const auto beta = add_library_song(facade, "Beta");
        gamma_song = add_library_song(facade, "Gamma");
        REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
        REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(alpha)));
        REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(beta)));
        alpha_id = item_id_at(facade, 0);
        beta_id = item_id_at(facade, 1);

        REQUIRE(facade.library_show().live()->selectServiceItem(0));
        REQUIRE(facade.library_show().program()->jumpToLine(2));
        REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Alpha"));
        REQUIRE(facade.library_show().program()->lineCursor() == 2);
    }

    void require_alpha_still_live(int expected_row)
    {
        REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Alpha"));
        REQUIRE(facade.library_show().program()->lineCursor() == 2);
        REQUIRE(facade.library_show().live()->service_item_index() == expected_row);
        REQUIRE(item_id_at(facade, expected_row) == alpha_id);
    }
};

}  // namespace

TEST_CASE("Adding to a service with nothing live sends nothing live", "[app][rundown]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const auto song = add_library_song(facade, "Alpha");
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);

    REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(song)));
    REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Word")));
    REQUIRE(facade.library_show().rundown()->items()->rowCount() == 2);
    REQUIRE(facade.library_show().live()->service_item_index() == -1);
    REQUIRE(facade.library_show().live()->current_title().isEmpty());
    REQUIRE(facade.library_show().stacks()->occupiedStacks().isEmpty());
}

TEST_CASE("Rundown edits leave the live item where it is", "[app][rundown]")
{
    LiveService s;
    auto& facade = s.facade;

    SECTION("append")
    {
        REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(s.gamma_song)));
        REQUIRE(facade.library_show().rundown()->items()->rowCount() == 3);
        s.require_alpha_still_live(0);
    }
    SECTION("insert above the live row shifts its index, not what is live")
    {
        REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(s.gamma_song), 0));
        s.require_alpha_still_live(1);
    }
    SECTION("divider, image and video adds")
    {
        REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Word"), 0));
        REQUIRE(facade.library_show().rundown()->addImage(QStringLiteral("slide.png")));
        REQUIRE(facade.library_show().rundown()->addVideo(QStringLiteral("clip.mp4")));
        REQUIRE_FALSE(facade.library_show().program()->videoMode());
        s.require_alpha_still_live(1);
    }
    SECTION("reorder moves the highlight with the item")
    {
        REQUIRE(facade.library_show().rundown()->moveItemTo(0, 1));
        s.require_alpha_still_live(1);
        REQUIRE(facade.library_show().rundown()->reorderItems({s.alpha_id, s.beta_id}));
        s.require_alpha_still_live(0);
    }
    SECTION("removing another item")
    {
        REQUIRE(facade.library_show().rundown()->removeItems({s.beta_id}).isEmpty());
        s.require_alpha_still_live(0);
    }
    SECTION("removing the live item keeps it on screen and clears the highlight")
    {
        REQUIRE(facade.library_show().rundown()->removeItems({s.alpha_id}).isEmpty());
        REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Alpha"));
        REQUIRE(facade.library_show().program()->lineCursor() == 2);
        REQUIRE(facade.library_show().live()->service_item_index() == -1);
    }
    SECTION("renaming a divider")
    {
        REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Word")));
        REQUIRE(facade.library_show().rundown()->setDivider(item_id_at(facade, 2), QStringLiteral("Sermon"), {})
                    .isEmpty());
        s.require_alpha_still_live(0);
    }
    SECTION("service theme overrides")
    {
        REQUIRE(facade.library()->updateService(facade.library_show().rundown()->serviceId(), {{QStringLiteral("themeMap"), QVariantMap{}}}).isEmpty());
        s.require_alpha_still_live(0);
    }
    SECTION("editing a different song item")
    {
        REQUIRE(facade.library_show().rundown()
                    ->updateSongItem(s.beta_id, QStringLiteral("Beta 2"),
                                           QString::fromUtf8(k_lyrics),
                                           QStringLiteral("v1 v2"))
                    .isEmpty());
        s.require_alpha_still_live(0);
    }
}

TEST_CASE("Editing the live song re-shows it in place", "[app][rundown]")
{
    LiveService s;
    auto& facade = s.facade;

    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(s.alpha_id, QStringLiteral("Alpha (new)"),
                                       QString::fromUtf8(k_lyrics), QStringLiteral("v1 v2"))
                .isEmpty());
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Alpha (new)"));
    REQUIRE(facade.library_show().program()->lineCursor() == 2);
    REQUIRE(facade.library_show().live()->service_item_index() == 0);

    // Shorter lyrics: the cursor clamps to the new last line.
    REQUIRE(facade.library_show().rundown()
                ->updateSongItem(s.alpha_id, QStringLiteral("Alpha (short)"),
                                       QStringLiteral("[V1]\nOnly line"), QStringLiteral("v1"))
                .isEmpty());
    REQUIRE(facade.library_show().live()->current_title() == QStringLiteral("Alpha (short)"));
    REQUIRE(facade.library_show().program()->lineCursor() == facade.library_show().program()->totalLines() - 1);
}

TEST_CASE("Rundown edits leave other stacks alone", "[app][rundown][stacks]")
{
    LiveService s;
    auto& facade = s.facade;

    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const auto lobby = facade.library_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    REQUIRE(facade.library_show().stacks()->setStackTypeDefault(QStringLiteral("bible"), lobby).isEmpty());
    const auto bible = facade.bible_repo()->import_bible(
        "KJV", "",
        {{.book = "John", .chapter = 3, .verse_num = 16, .text = "For God so loved"}});
    REQUIRE(facade.library_show().live()->play_bible_ref(bible, QStringLiteral("John"), 3, 16, 16));
    REQUIRE(facade.library_show().stacks()->occupiedStacks().size() == 2);

    facade.library_show().stacks()->setFocusedStackId(QStringLiteral("main"));
    REQUIRE(facade.library_show().rundown()->addSong(static_cast<qint64>(s.gamma_song)));
    REQUIRE(facade.library_show().rundown()->moveItemTo(2, 0));
    REQUIRE(facade.library_show().rundown()->removeItems({s.beta_id}).isEmpty());
    REQUIRE(facade.library_show().stacks()->occupiedStacks().size() == 2);
}

TEST_CASE("Settings and theme changes keep the live line", "[app][rundown]")
{
    LiveService s;
    auto& facade = s.facade;

    QVariantMap fields;
    fields.insert(QStringLiteral("ccliLicenceNumber"), QStringLiteral("12345"));
    REQUIRE(facade.updateAppSettings(fields).isEmpty());
    s.require_alpha_still_live(0);

    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stream")).contains(QStringLiteral("name")));
    s.require_alpha_still_live(0);
}

TEST_CASE("Rows removed or pinned together change all of them or none", "[app][rundown]")
{
    LiveService s;
    auto& rundown = *s.facade.library_show().rundown();
    REQUIRE(rundown.addSong(static_cast<qint64>(s.gamma_song)));
    const qint64 gamma_id = item_id_at(s.facade, 2);
    const auto stack_of = [&](int row) {
        return s.facade.library_show().rundown()->items()
            ->data(s.facade.library_show().rundown()->items()->index(row), ServiceItemModel::StackIdRole)
            .toString();
    };

    // An id not in the service: nothing changes, and it says why.
    CHECK_FALSE(rundown.setItemsStack({s.beta_id, 9999}, QStringLiteral("main")).isEmpty());
    CHECK(stack_of(1).isEmpty());
    CHECK_FALSE(rundown.removeItems({s.beta_id, 9999}).isEmpty());
    CHECK(s.facade.library_show().rundown()->items()->rowCount() == 3);

    CHECK(rundown.setItemsStack({s.beta_id, gamma_id}, QStringLiteral("main")).isEmpty());
    CHECK(stack_of(1) == QStringLiteral("main"));
    CHECK(stack_of(2) == QStringLiteral("main"));
    CHECK(rundown.setItemsStack({s.beta_id, gamma_id}, QString()).isEmpty());
    CHECK(stack_of(1).isEmpty());

    CHECK(rundown.removeItems({s.beta_id, gamma_id}).isEmpty());
    CHECK(s.facade.library_show().rundown()->items()->rowCount() == 1);
    s.require_alpha_still_live(0);
}

namespace {

/// Rows that count the writes that add to them. A divider titled "refused" is
/// refused, and one titled "broken" cannot be kept.
class CountedRows final : public seventhslide::test::MemoryRundownRows {
public:
    explicit CountedRows(int& adds)
        : MemoryRundownRows({})
        , adds_(adds)
    {
    }

    [[nodiscard]] std::string add(const std::vector<seventhslide::app::RundownRow>& rows,
                                  std::optional<int> at_index) override
    {
        ++adds_;
        for (const auto& row : rows) {
            const auto title = row.data.value("title", "");
            if (title == "broken") {
                throw std::runtime_error("disk full");
            }
            if (title == "refused") {
                return "Not this one.";
            }
        }
        return MemoryRundownRows::add(rows, at_index);
    }

private:
    int& adds_;
};

/// A rundown of CountedRows, A and Z in it, and a script engine whose
/// ``rundown`` it is.
struct AddsTogether {
    struct QtApp {
        QtApp() { seventhslide::test::ensure_qt_application(); }
    } qt_app;
    SessionFacade facade;
    QJSEngine engine;
    int adds = 0;
    seventhslide::app::RundownController& rundown = *facade.library_show().rundown();

    AddsTogether()
    {
        rundown.open_rundown(1, std::make_unique<CountedRows>(adds));
        REQUIRE(rundown.addDivider(QStringLiteral("A")));
        REQUIRE(rundown.addDivider(QStringLiteral("Z")));
        adds = 0;
        QJSEngine::setObjectOwnership(&rundown, QJSEngine::CppOwnership);
        engine.globalObject().setProperty(QStringLiteral("rundown"), engine.newQObject(&rundown));
    }

    /// ``call`` run as a view's script; what it returns, or throws.
    QJSValue run(const char* call) { return engine.evaluate(QString::fromUtf8(call)); }

    [[nodiscard]] std::string titles() const
    {
        std::string out;
        for (const auto& item : facade.library_show().session().service_items()) {
            out += item.data.value("title", "") + " ";
        }
        return out;
    }
};

}  // namespace

TEST_CASE("Rows added together are one write and one reading of the rundown", "[app][rundown]")
{
    AddsTogether t;
    QSignalSpy changed(&t.rundown, &seventhslide::app::RundownController::liveChanged);
    QSignalSpy errors(&t.rundown, &seventhslide::app::RundownController::errorOccurred);

    SECTION("at a place, in the order they were made")
    {
        const auto added = t.run("rundown.addTogether(() => ['B', 'C', 'D'].forEach("
                                 "title => rundown.addDivider(title)), 1)");
        CHECK(added.toBool());
        CHECK(t.titles() == "A B C D Z ");
        CHECK(t.adds == 1);
        CHECK(changed.count() == 1);
    }
    SECTION("at the end")
    {
        CHECK(t.run("rundown.addTogether(() => { rundown.addDivider('B'); rundown.addDivider('C') })").toBool());
        CHECK(t.titles() == "A Z B C ");
        CHECK(t.adds == 1);
        CHECK(changed.count() == 1);
    }
    SECTION("none made, nothing changes")
    {
        CHECK_FALSE(t.run("rundown.addTogether(() => {})").toBool());
        CHECK_FALSE(t.run("rundown.addTogether(null)").toBool());
        CHECK(t.adds == 0);
        CHECK(changed.count() == 0);
    }
    SECTION("a script that fails keeps what it had added, and says it failed")
    {
        CHECK(t.run("rundown.addTogether(() => { rundown.addDivider('B'); nothing.here() }, 0)").isError());
        CHECK(t.titles() == "B A Z ");
        CHECK(changed.count() == 1);
        // The next row goes straight in.
        CHECK(t.rundown.addDivider(QStringLiteral("C")));
        CHECK(t.titles() == "B A Z C ");
    }
    SECTION("rows that cannot be kept are none of them added, and that is said once")
    {
        CHECK_FALSE(t.run("rundown.addTogether(() => ['B', 'broken', 'C'].forEach("
                          "title => rundown.addDivider(title)), 1)")
                        .toBool());
        CHECK(t.titles() == "A Z ");
        CHECK(errors.count() == 1);
        CHECK(changed.count() == 0);
    }
    SECTION("one refused is said, and the rest go in where they were to")
    {
        CHECK(t.run("rundown.addTogether(() => ['B', 'refused', 'C'].forEach("
                    "title => rundown.addDivider(title)), 1)")
                  .toBool());
        CHECK(t.titles() == "A B C Z ");
        REQUIRE(errors.count() == 1);
        CHECK(errors.front().front().toString() == QStringLiteral("Not this one."));
        CHECK(changed.count() == 1);
    }
}
