// SlideFieldsSession: see slide_edit_session.hpp.

#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "background_theme_copier.hpp"
#include "canvas_rich_edit.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"
#include "freeform_slide_render.hpp"
#include "media_controller.hpp"
#include "qvariant_json.hpp"
#include "requested_size.hpp"
#include "rich_line_variant.hpp"
#include "schedule_controller.hpp"
#include "text_offsets.hpp"
#include "theme_controller.hpp"

#include <seventhslide/canvas/layout.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/object_properties.hpp>
#include <seventhslide/freeform/paint.hpp>
#include <seventhslide/freeform/tokens.hpp>
#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/parse/section_labels.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/theme/element_properties.hpp>
#include <seventhslide/theme/resolved_theme.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QTime>
#include <QTimer>

#include <tuple>
#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace seventhslide::app {

SlideFieldsSession::SlideFieldsSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
    , list_(this)
{
}

QString SlideFieldsSession::set(const QString& name, const QString& value)
{
    return owner_.apply(owner_.freeform_.set_field(name.toStdString(), value.toStdString()));
}

QString SlideFieldsSession::add(const QString& name)
{
    return owner_.apply(owner_.freeform_.add_field(name.toStdString()));
}

QString SlideFieldsSession::rename(const QString& from, const QString& to)
{
    return owner_.apply(owner_.freeform_.rename_field(from.toStdString(), to.toStdString()));
}

QString SlideFieldsSession::remove(const QString& name)
{
    return owner_.apply(owner_.freeform_.delete_field(name.toStdString()));
}

QString SlideFieldsSession::sanitize(const QString& raw) const
{
    return QString::fromStdString(freeform::sanitize_field_name(raw.toStdString()));
}

QStringList SlideFieldsSession::names() const
{
    QStringList out;
    if (!owner_.freeform_mode()) {
        return out;
    }
    for (const auto& row : owner_.freeform_.field_rows()) {
        out.push_back(QString::fromStdString(row.name));
    }
    return out;
}

QString SlideFieldsSession::freshName() const
{
    std::vector<std::string> taken;
    if (owner_.freeform_mode()) {
        for (const auto& row : owner_.freeform_.field_rows()) {
            taken.push_back(row.name);
        }
    }
    return QString::fromStdString(freeform::fresh_field_name(taken));
}

QString SlideFieldsSession::tokenFor(const QString& name, bool hide)
{
    return QString::fromStdString(freeform::field_token(name.toStdString(), hide));
}

QVariantList SlideFieldsSession::verseTokens()
{
    const auto examples = parse::section_token_values("v1", "v2");
    QVariantList out;
    for (const auto& token : parse::k_section_tokens) {
        const std::string name(token.name);
        out.push_back(QVariantMap{
            {QStringLiteral("name"), QString::fromStdString(name)},
            {QStringLiteral("example"), QString::fromStdString(examples.at(name))},
        });
    }
    return out;
}

int SlideFieldsSession::usage(const QString& name) const
{
    if (!owner_.freeform_mode()) {
        return 0;
    }
    return freeform::count_field_usage(owner_.freeform_.document(), name.toStdString());
}

QStringList SlideFieldsSession::tokenNames(const QStringList& songbooks) const
{
    QStringList out;
    if (!owner_.text_theme_mode()) {
        return out;
    }
    std::vector<std::string> books;
    books.reserve(static_cast<std::size_t>(songbooks.size()));
    for (const auto& book : songbooks) {
        books.push_back(book.toStdString());
    }
    for (const auto& name : layout::template_token_names(books)) {
        out.push_back(QString::fromStdString(name));
    }
    return out;
}

}  // namespace seventhslide::app
