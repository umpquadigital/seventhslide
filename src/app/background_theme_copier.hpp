#pragma once

// Copies a background theme into Freeform slides, its picture or video into the
// document's own files first: a slide names no others
// (freeform/background_copy.hpp).

#include <seventhslide/freeform/background_copy.hpp>
#include <seventhslide/freeform/document.hpp>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::session {
class Session;
}

namespace seventhslide::app {

class MediaController;
class OpenLibrary;

class BackgroundThemeCopier final : public QObject {
    Q_OBJECT

public:
    BackgroundThemeCopier(const session::Session& session,
                          const OpenLibrary& library,
                          MediaController& media,
                          QObject* parent = nullptr);

    /// Called once with what the theme gives a slide, or with nothing and
    /// why (a theme that is gone, a file that would not copy).
    using Done = std::function<void(std::optional<freeform::BackgroundCopy>, QString error)>;

    /// Copy output ``output_id``'s background theme ``theme_id`` into a slide
    /// of the document whose files ``owner`` has. ``done`` runs at once when
    /// nothing needs copying, or the theme or its file is gone, else once the
    /// copy is in.
    void copy(std::string_view output_id, std::string_view theme_id, std::string owner,
              Done done);

    /// ``doc`` with every picture or video a theme owns that its slides'
    /// backgrounds name (``/static/theme_backgrounds/...``, as a conversion
    /// names them) copied into ``owner``'s files, the slides naming the copy.
    /// ``done(doc, errors)`` runs at once when none is there to copy, else
    /// once all are in; a file that is gone, or would not copy, leaves its
    /// slides with no background.
    void own_theme_files(freeform::Document doc, std::string owner,
                         std::function<void(freeform::Document, QStringList)> done);

private:
    /// Called once with the URL of the document's copy, or with none and why.
    using Imported = std::function<void(std::string url, QString error)>;
    /// Copy the file ``url`` names into ``owner``'s files, called ``title``.
    void import_file(const std::string& url, bool video, const std::string& owner,
                     const std::string& title, Imported done);
    void on_import_finished(qint64 request_id, const QVariantMap& result);
    /// The name of a background theme that shows ``url``; empty for none.
    [[nodiscard]] std::string theme_name_of(std::string_view url) const;

    const session::Session& session_;
    const OpenLibrary& library_;
    MediaController& media_;
    std::map<qint64, Imported> pending_;
};

}  // namespace seventhslide::app
