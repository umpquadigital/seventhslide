#pragma once

// What the SessionFacade tests share: a Main output, a facade showing on it, an
// output's settings saved, a stack taken and its entry in the stacks' list, a
// demo song, song theme maps with a TH1 chip, a flat background theme, a style
// profile, a library Freeform, John 3 looked up, a browser's rows and a document
// store with no database. Split by controller like the app (test_facade_*.cpp).

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "qvariant_json.hpp"
#include "freeform_model_test_helpers.hpp"
#include "library_controller.hpp"
#include "media_import_helpers.hpp"
#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "theme_controller.hpp"
#include "slide_edit_session.hpp"
#include "text_edit_tools.hpp"
#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_resolver.hpp>

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/virtual_camera.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/session/stack_runtime.hpp>

#include <nlohmann/json.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QImage>
#include <QMetaObject>
#include <QPainter>
#include <QSignalSpy>
#include <QRectF>
#include <QSize>
#include <QStringList>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextDocument>
#include <chrono>
#include <filesystem>
#include <optional>
#include <source_location>
#include <string>
#include <vector>

using seventhslide::app::MediaBrowserModel;
using seventhslide::app::ServiceItemModel;
using seventhslide::app::SessionFacade;
using seventhslide::app::ShowConsole;
using seventhslide::app::ShowEngine;
using seventhslide::model::OutputConfig;
using seventhslide::model::ServiceItem;
using seventhslide::model::Song;
using seventhslide::test::DiskFacade;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::MediaFacade;
using seventhslide::test::MemoryFacade;

namespace seventhslide::test::facade {

using seventhslide::test::chip_pack;
using seventhslide::test::element_text;
using seventhslide::test::insert_song;
using seventhslide::test::new_stack;
using seventhslide::test::newest_freeform;
using seventhslide::test::rundown_row;

inline OutputConfig make_main()
{
    return {.id = "out-main", .name = "Main"};
}

/// A facade without a library, showing on Main.
struct MainFacade : private QtBootstrap, app::SessionFacade {
    MainFacade() { set_outputs({make_main()}); }
};

/// Main, and a second output called Hall.
inline std::vector<OutputConfig> main_and_hall()
{
    return {make_main(), {.id = "out-hall", .name = "Hall"}};
}

/// What building ``outputs`` takes, with no theme picks and no licence number.
/// It only refers to the measurer and the outputs.
inline session::StackBuildContext build_context(layout::ITextMeasurer& measurer,
                                                const std::vector<OutputConfig>& outputs)
{
    static const std::vector<std::string> no_priority;
    static const std::string no_licence;
    static const theme::OutputThemeMap no_picks;
    return {measurer, outputs, no_priority, no_licence, no_picks};
}

/// Put John 3:16 and 3:17 in the library as "KJV", choose that Bible and look
/// up the chapter: both verses are listed.
inline void choose_john_3(SessionFacade& facade)
{
    const std::vector<model::BibleVerse> verses{
        {.book = "John", .chapter = 3, .verse_num = 16, .text = "For God so loved the world"},
        {.book = "John", .chapter = 3, .verse_num = 17, .text = "For God sent not his Son"},
    };
    const auto bible_id = facade.bible_repo()->import_bible("KJV", "", verses);
    facade.refresh_library();
    REQUIRE(facade.bibles()->selectBible(static_cast<qint64>(bible_id)));
    REQUIRE(facade.bibles()->resolveBibleRef(QStringLiteral("John 3")).value(QStringLiteral("success")).toBool());
    REQUIRE(facade.bibles()->bibleVerses()->rowCount() == 2);
}

/// The rows of ``browser`` as "kind:name", in order.
[[nodiscard]] inline QStringList rows_of(const MediaBrowserModel* browser)
{
    QStringList out;
    for (int row = 0; row < browser->rowCount(); ++row) {
        const auto idx = browser->index(row);
        out.push_back(browser->data(idx, MediaBrowserModel::KindRole).toString() + QLatin1Char(':')
                      + browser->data(idx, MediaBrowserModel::NameRole).toString());
    }
    return out;
}

/// Objects on the slide the slide editor is showing.
inline int edited_object_count(SessionFacade& facade)
{
    const auto* slide = facade.slideEdit()->freeform_editor().current_slide();
    return slide != nullptr ? static_cast<int>(slide->objects.size()) : 0;
}

/// A text box with ``text`` on the slide the slide editor is showing, selected.
inline QString add_text(SessionFacade& facade, const QString& text)
{
    auto* objects = facade.slideEdit()->objects();
    const QString err = objects->insert(QStringLiteral("text"));
    if (!err.isEmpty()) {
        return err;
    }
    return objects->setText(objects->selection().value(QStringLiteral("id")).toString(), text, false,
                            false, false);
}

/// The id of ``facade``'s first output (a new library's Main has a fresh one).
inline QString first_output_id(const SessionFacade& facade)
{
    return QString::fromStdString(facade.library_show().session().outputs().front().id);
}

/// Save ``fields`` in the settings of the output called ``output``.
inline void set_output(SessionFacade& facade, const QString& output, const QVariantMap& fields,
                       std::source_location at = std::source_location::current())
{
    const auto answer = facade.library_show().outputSettings()->updateOutputSettings(output, fields);
    const auto error = answer.value(QStringLiteral("error")).toString().toStdString();
    INFO("output " << output.toStdString() << " set to " << app::to_json(QVariant(fields)).dump() << " at "
                   << at.file_name() << ':' << at.line() << ": " << error);
    REQUIRE(error.empty());
}

/// Stack ``id``'s entry in ``stacks.occupied``; empty while nothing is live or
/// cued on it.
[[nodiscard]] inline QVariantMap entry_of(SessionFacade& facade, const QString& id)
{
    for (const auto& row : facade.library_show().stacks()->occupiedStacks()) {
        if (row.toMap().value(QStringLiteral("id")).toString() == id) {
            return row.toMap();
        }
    }
    return {};
}

/// Take what is cued on ``stack`` live by a ``type`` transition of ``ms``.
inline void take(SessionFacade& facade, const QString& stack, const char* type, int ms,
                 std::source_location at = std::source_location::current())
{
    const auto error = facade.library_show().stacks()
                           ->transitionWith(stack, QString::fromUtf8(type), ms, QString())
                           .toStdString();
    INFO("stack " << stack.toStdString() << " taken by a " << type << " of " << ms << " ms at "
                  << at.file_name() << ':' << at.line() << ": " << error);
    REQUIRE(error.empty());
}

inline Song demo_song()
{
    return {
        .title = "Test Song",
        .lyrics = "[V1]\nPraise to the Lord\nThe Almighty\n\n[V2]\nO my soul praise Him\nFor He is thy health",
        .verse_order = "v1 v2"};
}

inline ServiceItem make_song_item(std::string title, std::string lyrics)
{
    return {.item_type = "song",
            .data = {{"title", title},
                     {"lyrics", lyrics},
                     {"verse_order", "v1"},
                     {"theme_map", nlohmann::json::object()}}};
}

/// Add a style profile and leave the active one active; its id.
inline qint64 new_profile(SessionFacade& facade, const QString& name)
{
    REQUIRE(facade.profiles()->createProfile(name).isEmpty());
    qint64 id = -1;
    for (const auto& row : facade.profiles()->styleProfiles()) {
        const auto profile = row.toMap();
        if (profile.value(QStringLiteral("name")).toString() == name) {
            id = profile.value(QStringLiteral("id")).toLongLong();
        }
    }
    REQUIRE(id >= 0);
    return id;
}

/// A new background theme of Main's in one flat ``color``; its id.
inline QString make_bg(SessionFacade& facade, const char* name, const char* color)
{
    const auto made = facade.library_show().themes()->create(
        QStringLiteral("Main"), QStringLiteral("bg"), QString::fromUtf8(name),
        {{QStringLiteral("background_type"), QStringLiteral("color")},
         {QStringLiteral("background_color"), QString::fromUtf8(color)}});
    REQUIRE_FALSE(made.contains(QStringLiteral("error")));
    const auto id = made.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    return id;
}

/// One output's entry in a theme map as QML holds it: ``pick`` ({theme, bg})
/// for ``category``.
inline QVariantMap in_category(const QString& category, const QVariantMap& pick)
{
    return {{category, pick}};
}

/// A song theme map with one arrangement whose TH1 chip selects ``chip``.
inline QVariantMap song_theme_map_with_chip(const QVariantMap& chip)
{
    const QVariantMap arrangement{{QStringLiteral("id"), QStringLiteral("a1")},
                                  {QStringLiteral("name"), QStringLiteral("Default")},
                                  {QStringLiteral("order"), QStringLiteral("TH1 V1")},
                                  {QStringLiteral("chips"), QVariantMap{{QStringLiteral("TH1"), chip}}}};
    return {{QStringLiteral("active"), QStringLiteral("a1")},
            {QStringLiteral("arrangements"), QVariantList{arrangement}}};
}

/// The TH1 chip's per-output map in a song theme map as QML receives it.
inline QVariantMap first_chip(const QVariant& theme_map)
{
    return theme_map.toMap()
        .value(QStringLiteral("arrangements"))
        .toList()
        .value(0)
        .toMap()
        .value(QStringLiteral("chips"))
        .toMap()
        .value(QStringLiteral("TH1"))
        .toMap();
}

/// A library Freeform with ``slides`` slides, each holding one text box.
inline qint64 add_library_freeform(SessionFacade& facade, const std::string& name, int slides)
{
    auto doc = seventhslide::freeform::make_document(name, {facade.library_show().session().primary_output()->id});
    for (int i = 1; i < slides; ++i) {
        REQUIRE(seventhslide::freeform::insert_slide(doc, i).ok);
    }
    for (auto& slide : doc.decks[0].slides) {
        seventhslide::freeform::Object box;
        box.w = 400;
        box.h = 100;
        box.text = name;
        slide.objects.push_back(box);
    }
    seventhslide::model::FreeformItem item{.name = name, .document = doc.to_json()};
    const auto id = facade.freeform_repo()->create_item(item);
    facade.refresh_library();
    return static_cast<qint64>(id);
}

/// A document store with no database behind it: the one seam the Freeform
/// editor keeps, so it runs without a library.
class FakeDocumentStore final : public seventhslide::app::IFreeformDocumentStore {
public:
    std::optional<seventhslide::freeform::Document> stored;
    std::optional<seventhslide::freeform::Document> committed;
    std::int64_t committed_id = -1;
    QString commit_error;

    [[nodiscard]] std::optional<seventhslide::freeform::Document> load_freeform_document(
        std::int64_t) override
    {
        return stored;
    }
    [[nodiscard]] QString commit_freeform_document(
        std::int64_t id, const seventhslide::freeform::Document& doc) override
    {
        if (!commit_error.isEmpty()) {
            return commit_error;
        }
        committed_id = id;
        committed = doc;
        return {};
    }
};

}  // namespace seventhslide::test::facade
