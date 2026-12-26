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
#include "media_controller.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/freeform/limits.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/layout/overlays.hpp>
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

QString SessionFacade::saveSongAsFreeform(qint64 song_id, const QString& name)
try {
    if (!freeform_library_->repo() || !song_repo()) {
        return refusal::no_library();
    }
    const auto song = song_id < 0 ? std::nullopt : song_repo()->get(song_id);
    if (!song) {
        return refusal::song_gone();
    }
    build::SlideBuildInput in;
    in.kind = build::BuildKind::Song;
    in.selection.kind = model::ContentKind::Song;
    in.song = *song;
    scene::FreeformConvertOptions opts;
    opts.values =
        layout::song_template_vars(*song, open_library_.settings().ccli_licence_number);
    return save_built(std::move(in), std::move(opts), name, song->title);
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SessionFacade::saveBibleAsFreeform(int verse_start, int verse_end, const QString& name)
try {
    const qint64 bible_id = bibles_->selectedBibleId();
    if (bible_id < 0) {
        return refusal::no_bible_chosen();
    }
    if (!freeform_library_->repo()) {
        return refusal::no_library();
    }
    const auto live = bibles_->bible_passage(bible_id, bibles_->selectedBibleBook(),
                                             bibles_->selectedBibleChapter(), verse_start, verse_end);
    if (!live) {
        return refusal::passage_not_found();
    }
    build::SlideBuildInput in;
    in.kind = build::BuildKind::Bible;
    in.selection.kind = model::ContentKind::Bible;
    in.bible = *live;
    scene::FreeformConvertOptions opts;
    opts.values = scene::bible_ref_token_values(*live);
    return save_built(std::move(in), std::move(opts), name, live->ref);
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SessionFacade::save_built(build::SlideBuildInput in,
                                  scene::FreeformConvertOptions opts,
                                  const QString& name,
                                  const std::string& title)
{
    in.selection.theme_priority = library_engine_->session().theme_priority();
    in.outputs = library_engine_->session().outputs();
    opts.values.insert_or_assign(std::string(layout::k_organization_token),
                                 open_library_.settings().organization_name);
    const auto built = build::build_slides(in, previews_.measurer());
    const auto trimmed = name.trimmed();
    opts.name = trimmed.isEmpty() ? title : trimmed.toStdString();
    return save_converted(scene::document_from_build(built, in.outputs, previews_.measurer(), opts));
}

QString SessionFacade::saveImagesAsFreeform(const QStringList& filenames,
                                            const QVariantList& folder_ids, const QString& name)
try {
    auto* media = media_repo();
    if (!freeform_library_->repo() || media == nullptr) {
        return refusal::no_library();
    }
    const auto folders = parse_id_list(folder_ids);
    if (!folders) {
        return refusal::folder_gone();
    }
    std::vector<model::MediaFile> pictures;
    for (const auto folder : *folders) {
        if (!media->folders(db::MediaKind::Image).get(folder)) {
            return refusal::folder_gone();
        }
        for (const auto& filename : media->list_folder_filenames(db::MediaKind::Image, folder)) {
            pictures.push_back(media->get_file(db::MediaKind::Image, filename)
                                   .value_or(model::MediaFile{.filename = filename, .display_name = {}}));
        }
    }
    for (const auto& filename : filenames) {
        auto file = media->get_file(db::MediaKind::Image, filename.toStdString());
        if (!file) {
            return refusal::media_file_gone();
        }
        pictures.push_back(std::move(*file));
    }
    if (pictures.empty()) {
        return tr("There are no images in that folder.");
    }
    build::SlideBuildInput in;
    in.selection.kind = model::ContentKind::Image;
    in.selection.theme_priority = library_engine_->session().theme_priority();
    in.outputs = library_engine_->session().outputs();
    if (in.outputs.empty()) {
        return tr("There are no outputs for the slides to go to.");
    }
    const auto built = build::build_slides(in, previews_.measurer());
    return save_converted(scene::document_from_pictures(built, in.outputs, previews_.measurer(),
                                                        name.trimmed().toStdString(),
                                                        open_library_.settings().organization_name,
                                                        pictures));
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SessionFacade::save_converted(freeform::Document doc)
{
    if (const auto why = why_fonts_still_coming(doc); !why.isEmpty()) {
        return why;
    }
    // Kept only if it would load again.
    if (const auto why = freeform::limits_refusal(doc); !why.empty()) {
        return QString::fromStdString(why);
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
    if (!saving->id) {
        saving->waited = true;
        return {};
    }
    return *saving->id < 0 ? tr("The Freeform item was not saved: no library is open.") : QString();
}

} // namespace seventhslide::app
