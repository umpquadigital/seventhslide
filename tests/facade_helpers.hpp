#pragma once

// SessionFacade as the tests open it: each type is the facade and an open
// library in one line, and a library that does not open fails the test.

#include "facade_all.hpp"
#include "file_test_helpers.hpp"
#include "row_signals.hpp"
#include "test_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/sync/changed.hpp>

#include <QString>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

struct MemoryFacade : app::SessionFacade {
    MemoryFacade() { REQUIRE(open_memory_database()); }
};

/// MemoryFacade with a media folder of its own: ``media_root()``, until a
/// test sets another or closes the library.
struct MediaFacade : private TempDir, MemoryFacade {
    MediaFacade() { set_media_root(path); }
};

/// A facade on ``dir``'s "library.db", made if it is not there.
struct DiskFacade : app::SessionFacade {
    explicit DiskFacade(const std::filesystem::path& dir)
    {
        REQUIRE(open_database(dir / "library.db"));
    }
};

/// A facade on the active library of the registry in ``data_dir``, as the app
/// opens one.
struct LibrariesFacade : app::SessionFacade {
    explicit LibrariesFacade(const std::filesystem::path& data_dir)
    {
        REQUIRE(init_libraries(data_dir));
    }
};

/// ``Facade`` in a folder of its own, deleted after it.
template <class Facade>
struct InOwnFolder : private TempDir, Facade {
    InOwnFolder() : Facade(static_cast<const TempDir&>(*this).path) {}
};

/// Give the library show ``outputs``, kept in the open library: what an edit of
/// one starts from.
inline void keep_outputs(app::SessionFacade& facade, std::vector<model::OutputConfig> outputs)
{
    facade.open_library().config()->save_outputs(outputs);
    facade.set_outputs(std::move(outputs));
}

/// Put a song in the open library; its id. The lists show it once they are
/// read again. An empty ``order`` stores none: read back, the song has the order
/// its words are in.
inline std::int64_t insert_song(app::SessionFacade& facade, const std::string& title,
                                const std::string& lyrics, const std::string& order = "v1")
{
    model::Song song{.title = title, .lyrics = lyrics, .verse_order = order};
    return facade.song_repo()->insert(song);
}

/// The id of the Freeform item added last; -1 for none.
inline qint64 newest_freeform(app::SessionFacade& facade)
{
    qint64 newest = -1;
    for (const auto& item : facade.freeform_repo()->list_items()) {
        newest = std::max<qint64>(newest, item.id.value_or(-1));
    }
    return newest;
}

/// Make a Freeform item called ``name`` and open it in the slide editor: its id.
inline qint64 new_freeform(app::SessionFacade& facade, const char* name)
{
    const auto id = facade.freeformLibrary()->createFreeform(QString::fromUtf8(name));
    REQUIRE(id > 0);
    REQUIRE(facade.slideEdit()->openFreeform(id));
    return id;
}

/// Put a text box of ``words`` on the slide ``objects`` edits, and select it: its id.
inline QString add_text(app::SlideObjectsSession& objects, const QString& words)
{
    REQUIRE(objects.insert(QStringLiteral("text")).isEmpty());
    const auto id = objects.selection().value(QStringLiteral("id")).toString();
    REQUIRE(objects.setText(id, words, false, false, false).isEmpty());
    return id;
}

/// Make a theme of ``kind`` with ``style`` on the first output; its id.
inline QString make_theme(app::ThemeController& themes, const QString& kind, const QString& name,
                          const QVariantMap& style = {})
{
    const auto main = QString::fromStdString(themes.session().outputs().front().id);
    const auto id = themes.create(main, kind, name, style).value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    return id;
}

/// Add a stack to the library show; its id.
inline QString new_stack(app::SessionFacade& facade, const char* name, const char* icon = "")
{
    auto* stacks = facade.library_show().stacks();
    REQUIRE(stacks->addStack(QString::fromUtf8(name), QString::fromUtf8(icon)).isEmpty());
    return stacks->stacks().back().toMap().value(QStringLiteral("id")).toString();
}

/// Save a page for ``url`` in the library, ``more`` its other fields; its id.
inline qint64 save_page(app::SessionFacade& facade, const QString& url, QVariantMap more = {})
{
    more.insert(QStringLiteral("url"), url);
    const auto saved = facade.webLibrary()->savePage(-1, more);
    REQUIRE(saved.contains(QStringLiteral("id")));
    return saved.value(QStringLiteral("id")).toLongLong();
}

/// Put ``bytes`` in the open library as the file ``name``, called ``title``.
inline void add_file(app::SessionFacade& facade, db::MediaKind kind, std::string_view name,
                     std::string_view title, const std::string& bytes)
{
    write_file(facade.media_root() / db::media_subdir(kind) / name, bytes);
    facade.media_repo()->upsert_file(kind, name, title);
}

/// What the app does after a sync that changed records of ``tables``: each list
/// of them is read again.
inline void after_sync(app::SessionFacade& facade, std::initializer_list<const char*> tables)
{
    sync::Changed changed;
    for (const auto* table : tables) {
        changed.add(table, "");
    }
    facade.reload_after_sync(changed);
}

/// The id of ``show``'s first output.
inline QString first_output_id(const app::ShowConsole& show)
{
    return QString::fromStdString(show.session().outputs().front().id);
}

/// The id of ``facade``'s first output (a new library's Main has a fresh one).
inline QString first_output_id(const app::SessionFacade& facade)
{
    return first_output_id(facade.library_show());
}

/// The id of ``show``'s output called ``name``.
inline QString output_id(const app::ShowConsole& show, const QString& name)
{
    const auto& outputs = show.session().outputs();
    const auto found = std::ranges::find(outputs, name.toStdString(), &model::OutputConfig::name);
    REQUIRE((found != outputs.end()));
    return QString::fromStdString(found->id);
}

/// The id of the library show's output called ``name``.
inline QString output_id(const app::SessionFacade& facade, const QString& name)
{
    return output_id(facade.library_show(), name);
}

/// What the open service's rundown gives for ``role`` in row ``row``.
inline QVariant rundown_row(app::SessionFacade& facade, int row, int role)
{
    return cell(*facade.library_show().rundown()->items(), row, role);
}

/// The address of the file or folder ``path``, as a file dialog gives it.
inline QString url_of(const std::filesystem::path& path)
{
    return QUrl::fromLocalFile(QString::fromStdString(path.string())).toString();
}

}  // namespace seventhslide::test
