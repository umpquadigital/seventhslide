// SessionFacade: turning a song, a Bible passage or images into a Freeform item.
//
// One slice of SessionFacade (the class is declared in session_facade.hpp):
// "Save as Freeform" from a library song, a Bible reference and images. Each
// converts, copies into the new item's own files any file a background theme
// owns that its slides name, then stores the result through the library.

#include "session_facade.hpp"

#include "background_theme_copier.hpp"
#include "bible_library_controller.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"
#include "freeform_library_controller.hpp"
#include "font_controller.hpp"
#include "library_controller.hpp"
#include "media_controller.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/freeform/limits.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/scene/freeform_convert.hpp>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

QString SessionFacade::why_fonts_still_coming(const freeform::Document& doc) const
{
    // A Freeform item keeps where each line broke: laid out in the stand-in,
    // it would keep the stand-in's breaks once the font came.
    for (const auto& family : db::font_families_named_in(doc.to_json())) {
        for (const auto& path : fonts_->files_not_here(family)) {
            if (media_->on_its_way(path)) {
                return tr("The font “%1” is still on its way from another computer. Save as "
                          "Freeform once it has come, so the words are laid out in it.")
                    .arg(QString::fromStdString(family));
            }
        }
    }
    return {};
}

QVariantMap SessionFacade::saveSongAsFreeform(qint64 song_id, const QString& name)
try {
    QVariantMap out;
    out.insert(QStringLiteral("id"), static_cast<qint64>(-1));
    if (!freeform_library_->repo() || !song_repo()) {
        out.insert(QStringLiteral("error"), refusal::no_library());
        return out;
    }
    const auto song = song_id < 0 ? std::nullopt : song_repo()->get(song_id);
    if (!song) {
        out.insert(QStringLiteral("error"), refusal::song_gone());
        return out;
    }
    build::SlideBuildInput in;
    in.kind = build::BuildKind::Song;
    in.selection.kind = model::ContentKind::Song;
    in.selection.theme_priority = library_engine_->session().theme_priority();
    in.outputs = library_engine_->session().outputs();
    in.song = *song;
    in.ccli_licence_number = open_library_.settings().ccli_licence_number;
    const auto built = build::build_slides(in, previews_.measurer());
    scene::FreeformConvertOptions opts;
    const auto trimmed = name.trimmed();
    opts.name = trimmed.isEmpty() ? song->title : trimmed.toStdString();
    if (opts.name.empty()) {
        opts.name = "Untitled";
    }
    // The tokens go out whatever the toggle says - a title design may use
    // ``{song-title}`` or ``{authors}`` for its own reasons. The toggle only
    // decides whether the notice elements paint.
    opts.copyright_vars =
        scene::copyright_token_values(*song, open_library_.settings().ccli_licence_number);
    opts.song_copyright = song->show_copyright;
    auto doc =
        scene::document_from_build(built, in.outputs, previews_.measurer(), opts);
    if (const auto why = why_fonts_still_coming(doc); !why.isEmpty()) {
        out.insert(QStringLiteral("error"), why);
        return out;
    }
    return save_converted(std::move(doc));
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QVariantMap SessionFacade::saveBibleAsFreeform(int verse_start, int verse_end,
                                              const QString& name)
try {
    QVariantMap out;
    out.insert(QStringLiteral("id"), static_cast<qint64>(-1));
    const qint64 bible_id = bibles_->selectedBibleId();
    if (bible_id < 0) {
        out.insert(QStringLiteral("error"), refusal::no_bible_chosen());
        return out;
    }
    return save_bible_ref_as_freeform(bible_id, bibles_->selectedBibleBook(),
                                      bibles_->selectedBibleChapter(), verse_start, verse_end,
                                      name);
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QVariantMap SessionFacade::save_bible_ref_as_freeform(qint64 bible_id,
                                                      const QString& book_name,
                                                      int chapter,
                                                      int verse_start,
                                                      int verse_end,
                                                      const QString& name)
{
    QVariantMap out;
    out.insert(QStringLiteral("id"), static_cast<qint64>(-1));
    if (!freeform_library_->repo()) {
        out.insert(QStringLiteral("error"), refusal::no_library());
        return out;
    }
    auto live = bibles_->bible_passage(bible_id, book_name, chapter, verse_start, verse_end);
    if (!live) {
        out.insert(QStringLiteral("error"), refusal::passage_not_found());
        return out;
    }
    build::SlideBuildInput in;
    in.kind = build::BuildKind::Bible;
    in.selection.kind = model::ContentKind::Bible;
    in.selection.theme_priority = library_engine_->session().theme_priority();
    in.outputs = library_engine_->session().outputs();
    in.bible.chapter = live->chapter;
    in.bible.verses = live->verses;
    const auto built = build::build_slides(in, previews_.measurer());
    scene::FreeformConvertOptions opts;
    const auto trimmed = name.trimmed();
    opts.name = trimmed.isEmpty() ? live->ref : trimmed.toStdString();
    if (opts.name.empty()) {
        opts.name = "Untitled";
    }
    opts.bible_ref_vars = scene::bible_ref_token_values(*live);
    auto doc =
        scene::document_from_build(built, in.outputs, previews_.measurer(), opts);
    if (const auto why = why_fonts_still_coming(doc); !why.isEmpty()) {
        out.insert(QStringLiteral("error"), why);
        return out;
    }
    return save_converted(std::move(doc));
}

QVariantMap SessionFacade::saveImagesAsFreeform(const QStringList& filenames,
                                               const QVariantList& folder_ids, const QString& name)
try {
    const auto refused = [](const QString& why) {
        return QVariantMap{{QStringLiteral("id"), static_cast<qint64>(-1)},
                           {QStringLiteral("error"), why}};
    };
    auto* media = media_repo();
    if (!freeform_library_->repo() || media == nullptr) {
        return refused(refusal::no_library());
    }
    const auto folders = parse_id_list(folder_ids);
    if (!folders) {
        return refused(refusal::folder_gone());
    }
    std::vector<std::string> pictures;
    for (const auto folder : *folders) {
        if (!media->folders(db::MediaKind::Image).get(folder)) {
            return refused(refusal::folder_gone());
        }
        for (const auto& item : media->list_folder_items(db::MediaKind::Image, folder)) {
            pictures.push_back(item.filename);
        }
    }
    for (const auto& filename : filenames) {
        if (!media->get_file(db::MediaKind::Image, filename.toStdString())) {
            return refused(refusal::media_file_gone());
        }
        pictures.push_back(filename.toStdString());
    }
    if (pictures.empty()) {
        return refused(tr("There are no images in that folder."));
    }
    build::SlideBuildInput in;
    in.selection.kind = model::ContentKind::Image;
    in.selection.theme_priority = library_engine_->session().theme_priority();
    in.outputs = library_engine_->session().outputs();
    if (in.outputs.empty()) {
        return refused(tr("There are no outputs for the slides to go to."));
    }
    const auto built = build::build_slides(in, previews_.measurer());
    auto doc = scene::document_from_pictures(built, in.outputs, previews_.measurer(),
                                             name.trimmed().toStdString(), pictures);
    if (const auto why = why_fonts_still_coming(doc); !why.isEmpty()) {
        return refused(why);
    }
    return save_converted(std::move(doc));
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QVariantMap SessionFacade::save_converted(freeform::Document doc)
{
    // Kept only if it would load again.
    if (const auto why = freeform::limits_refusal(doc); !why.empty()) {
        return {{QStringLiteral("id"), static_cast<qint64>(-1)},
                {QStringLiteral("error"), QString::fromStdString(why)}};
    }
    // Saved once its slides own their backgrounds: at once,
    // or, where a background theme's own picture or video is copied into the
    // library first, once that is in, and only into the library it came from.
    struct Saving {
        bool waited = false;
        std::optional<qint64> id;
    };
    auto saving = std::make_shared<Saving>();
    const std::string library = db::library_uid(*open_library_.database());
    // The item's uid is chosen now: the theme's files are copied in as its own
    // before it is stored.
    const auto owner = freeform::new_own_media_owner();
    bg_copier_->own_theme_files(std::move(doc), owner, [this, saving, library, owner](
                                                           freeform::Document owned,
                                                           const QStringList& errors) {
        for (const auto& e : errors) {
            emit errorOccurred(e);
        }
        if (!saving->waited) {
            saving->id = freeform_library_->add_document(std::move(owned), owner);
            return;
        }
        // Not under the caller's catch: a failure is reported here.
        try {
            auto* db = open_library_.database();
            if (db == nullptr || db::library_uid(*db) != library) {
                emit errorOccurred(tr("The Freeform item was not saved: its library was "
                                      "closed while its backgrounds were copied in."));
                return;
            }
            if (freeform_library_->add_document(std::move(owned), owner) < 0) {
                emit errorOccurred(tr("The Freeform item was not saved: no library is open."));
            }
        } catch (const std::exception& ex) {
            emit errorOccurred(report_entry_error("save_converted", ex));
        }
    });
    QVariantMap out;
    out.insert(QStringLiteral("id"), static_cast<qint64>(-1));
    out.insert(QStringLiteral("error"), QString{});
    if (!saving->id) {
        saving->waited = true;
        return out;
    }
    if (*saving->id < 0) {
        out.insert(QStringLiteral("error"), tr("The Freeform item was not saved: no library is open."));
        return out;
    }
    out.insert(QStringLiteral("id"), *saving->id);
    return out;
}

} // namespace seventhslide::app
