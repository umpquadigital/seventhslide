// The Download dialog: what it shows and gets is the link's in its field.

#include <catch2/catch_test_macros.hpp>

#include "download_controller.hpp"
#include "facade_helpers.hpp"
#include "fake_tool.hpp"
#include "test_qml.hpp"
#include "test_temp_dir.hpp"
#include "tool_jobs.hpp"
#include "tools_controller.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/platform/tools.hpp>

#include <QMetaObject>
#include <QObject>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <string>

using seventhslide::test::call;

namespace {

/// The dialog on a library's session with no yt-dlp to run, so that the test
/// gives the answers.
struct Download {
    seventhslide::test::TempDir dir;
    seventhslide::test::DiskFacade facade{dir.path};
    seventhslide::test::QmlScene scene;
    QObject* dialog = nullptr;

    /// Opened from Audio when ``audio``, else from Videos.
    explicit Download(bool audio = false)
    {
        facade.tools()->set_search(seventhslide::platform::ToolSearch{.platform_id = "linux"});
        QObject* window = scene.create(R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    required property Ui.SessionFacade session
    property alias dialog: dialog
    Ui.DownloadDialog { id: dialog; session: win.session }
}
)QML",
            QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/")),
            {{QStringLiteral("session"),
              QVariant::fromValue<seventhslide::app::SessionFacade*>(&facade)}});
        REQUIRE(window != nullptr);
        dialog = window->property("dialog").value<QObject*>();
        REQUIRE(dialog != nullptr);
        call(dialog, "openDialog", audio);
    }

    /// Type ``link`` in the field, which tells the dialog of each key.
    void type_link(const char* link)
    {
        REQUIRE(QMetaObject::invokeMethod(seventhslide::test::need_qml_object(dialog, "DialogField"),
                                          "edited", Q_ARG(QString, QString::fromLatin1(link))));
    }

    /// Press Look up: the request it waits for.
    qint64 look_up()
    {
        call(dialog, "lookUp");
        REQUIRE(dialog->property("looking").toBool());
        return dialog->property("lookupId").toLongLong();
    }

    void answer(qint64 request, const char* title, const QVariantList& heights)
    {
        emit facade.download()->lookupFinished(
            request, {{QStringLiteral("ok"), true},
                      {QStringLiteral("playlist"), false},
                      {QStringLiteral("title"), QString::fromLatin1(title)},
                      {QStringLiteral("heights"), heights},
                      {QStringLiteral("hasVideo"), !heights.isEmpty()}});
    }

    [[nodiscard]] QString title() const
    {
        return dialog->property("info").toMap().value(QStringLiteral("title")).toString();
    }
    [[nodiscard]] QString get() const { return dialog->property("get").toString(); }
};

} // namespace

TEST_CASE("An answer for a link edited since is passed over", "[ui][download]")
{
    Download d;
    d.type_link("https://v.example/first");
    const qint64 first = d.look_up();
    d.type_link("https://v.example/second");
    CHECK_FALSE(d.dialog->property("looking").toBool());
    d.answer(first, "First", {720});
    CHECK(d.title().isEmpty());
    CHECK_FALSE(d.dialog->property("acceptEnabled").toBool());

    // The link in the field, looked up while the first one's answer is still
    // to come.
    const qint64 second = d.look_up();
    d.answer(first, "First", {720});
    CHECK(d.title().isEmpty());
    d.answer(second, "Second", {720});
    CHECK(d.title() == QStringLiteral("Second"));
    CHECK(d.dialog->property("acceptEnabled").toBool());
}

TEST_CASE("A look-up is stopped once its link is edited or its dialog closed", "[ui][download]")
{
    Download d;
    seventhslide::test::need_fake_tool(d.dir.path, "yt-dlp", "while :; do sleep 0.1; done\n");
    d.facade.tools()->set_search({.path_env = d.dir.path.string(),
                                  .platform_id = seventhslide::test::tool_platform()});
    const auto& jobs = d.facade.tools()->jobs();
    const std::string ytdlp(seventhslide::platform::k_tool_ytdlp);
    d.type_link("https://v.example/first");
    (void)d.look_up();
    REQUIRE(QTest::qWaitFor([&] { return jobs.running(ytdlp).has_value(); },
                            seventhslide::test::k_tool_wait_ms));

    SECTION("edited")
    {
        d.type_link("https://v.example/second");
    }
    SECTION("closed")
    {
        call(d.dialog, "close");
        CHECK_FALSE(d.dialog->property("looking").toBool());
    }
    CHECK(QTest::qWaitFor([&] { return !jobs.has_jobs(ytdlp); },
                          seventhslide::app::ToolJobs::k_grace_ms + seventhslide::test::k_tool_wait_ms));
}

TEST_CASE("Accepting gets what was looked up", "[ui][download]")
{
    Download d;
    d.type_link("https://v.example/film");
    d.answer(d.look_up(), "Film", {720});
    const QSignalSpy started(d.dialog, SIGNAL(started(QVariant)));
    call(d.dialog, "submit");
    CHECK_FALSE(d.dialog->property("open").toBool());
    CHECK(started.size() == 1);
}

TEST_CASE("What to get is picked for one link and not the next", "[ui][download]")
{
    SECTION("from Videos: the best picture, unless there is only sound")
    {
        Download d;
        d.type_link("https://v.example/song");
        d.answer(d.look_up(), "Song", {});
        CHECK(d.get() == QStringLiteral("audio"));
        d.type_link("https://v.example/film");
        d.answer(d.look_up(), "Film", {2160, 1080});
        CHECK(d.get() == QStringLiteral("0"));

        // A height the next link does not have.
        d.dialog->setProperty("get", 1080);
        d.type_link("https://v.example/clip");
        d.answer(d.look_up(), "Clip", {720, 480});
        CHECK(d.get() == QStringLiteral("0"));
    }
    SECTION("from Audio: the sound")
    {
        Download d(true);
        d.type_link("https://v.example/film");
        d.answer(d.look_up(), "Film", {2160, 1080});
        CHECK(d.get() == QStringLiteral("audio"));
    }
}
