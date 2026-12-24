// SlideObjectsSession: the objects on the slide or theme open, and the
// canvas commands that are the same for either editor, through
// canvas::EditorCommands (see slide_edit_session.hpp).

#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "object_geometry_qml.hpp"
#include "qml_ids.hpp"
#include "canvas_rich_edit.hpp"
#include "refusals.hpp"
#include "qvariant_json.hpp"
#include "rich_line_variant.hpp"

#include <seventhslide/db/timer_names.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/object_properties.hpp>
#include <seventhslide/freeform/paint.hpp>
#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/theme/element_properties.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include <QTime>

#include <algorithm>
#include <utility>

namespace seventhslide::app {

namespace {

/// What every object tells the window beside its properties.
void add_identity(QVariantMap& m, const canvas::Object& o)
{
    m.insert(QStringLiteral("id"), QString::fromStdString(o.id));
    m.insert(QStringLiteral("type"), QString::fromUtf8(canvas::to_string(o.type)));
    m.insert(QStringLiteral("text"), QString::fromStdString(o.text));
    m.insert(QStringLiteral("plain"), plain_of(o));
    m.insert(QStringLiteral("z"), o.z);
    m.insert(QStringLiteral("locked"), o.locked);
    m.insert(QStringLiteral("flip_h"), o.flip_h);
    m.insert(QStringLiteral("flip_v"), o.flip_v);
    m.insert(QStringLiteral("group_id"), QString::fromStdString(o.group_id));
    m.insert(QStringLiteral("transition_type"), transition_type_label(o.transition));
    m.insert(QStringLiteral("transition_ms"), o.transition.duration_ms);
    // The effects whole, for the stage's items, which paint them as the
    // output does; and how far they reach past the box, for their room.
    m.insert(QStringLiteral("effects"), to_qvariant(nlohmann::json(o.effects)));
    m.insert(QStringLiteral("effects_reach"), canvas::effects_reach(o.effects));
    // The paragraphs the same way, and whether they are anything but the
    // default (the stage then draws the words as the output does).
    m.insert(QStringLiteral("paragraph"), to_qvariant(nlohmann::json(o.paragraph)));
    m.insert(QStringLiteral("paragraph_set"),
             o.paragraph != canvas::Paragraph{} || o.text.find("<p=") != std::string::npos);
    // A picture's adjustments whole, for the stage's picture item.
    m.insert(QStringLiteral("picture"), to_qvariant(nlohmann::json(o.picture)));
}

/// A Freeform object by the names the property table takes, as it paints.
[[nodiscard]] QVariantMap object_map(const freeform::Object& obj)
{
    QVariantMap m = to_qvariant(freeform::object_property_values(obj)).toMap();
    add_identity(m, obj);
    m.insert(QStringLiteral("binding"), QStringLiteral("static"));
    m.insert(QStringLiteral("cue_linked"), obj.cue_linked);
    m.insert(QStringLiteral("show_upcoming"), obj.show_upcoming);
    return m;
}

/// A theme element the same way, with the element's own values beside.
[[nodiscard]] QVariantMap element_map(const theme::Element& el)
{
    QVariantMap m = to_qvariant(theme::element_property_values(el)).toMap();
    add_identity(m, el.object);
    m.insert(QStringLiteral("binding"), QString::fromUtf8(theme::to_string(el.binding)));
    m.insert(QStringLiteral("cue_linked"), false);
    m.insert(QStringLiteral("show_upcoming"), false);
    return m;
}

}  // namespace

SlideObjectsSession::SlideObjectsSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
    , canvas_(&owner.freeform_)
{
    connect(this, &SlideObjectsSession::documentChanged, this, [this] {
        canvas_objects_ = build_canvas_objects();
        canvas_model_.apply(canvas_objects_);
        emit canvasObjectsChanged();
    });
    connect(this, &SlideObjectsSession::selectionChanged, this, &SlideObjectsSession::clockTimersChanged);
}

QString SlideObjectsSession::draw(const QVariantList& points, bool smooth, bool closed)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    std::vector<geom::PathPoint> path;
    path.reserve(static_cast<std::size_t>(points.size()));
    for (const auto& entry : points) {
        const auto pt = entry.toList();
        if (pt.size() >= 2) {
            path.push_back({.x = pt[0].toDouble(), .y = pt[1].toDouble(), .smooth = smooth});
        }
    }
    return apply(owner_.freeform_.add_drawn(std::move(path), closed));
}

QString SlideObjectsSession::insert(const QString& type, const QVariantMap& options)
{
    if (type == QLatin1StringView("message")) {
        return owner_.text_theme_mode()  ? apply(owner_.theme_editor_.insert_message())
               : owner_.freeform_mode() ? apply(owner_.freeform_.add_message())
                                        : refusal::nothing_open();
    }
    const auto kind = freeform::object_type_from_string(type.toStdString());
    const auto shape = geom::shape_kind_from_string(
        options.value(QStringLiteral("shapeKind"), QStringLiteral("rectangle"))
            .toString().toStdString());
    if (owner_.text_theme_mode()) {
        const auto binding = theme::element_binding_from_string(
            options.value(QStringLiteral("binding"), QStringLiteral("static"))
                .toString().toStdString());
        return apply(owner_.theme_editor_.insert(
            kind, binding, std::string(geom::to_string(shape))));
    }
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    auto& ed = owner_.freeform_;
    switch (kind) {
    case canvas::ObjectType::Text:
        return apply(ed.add_text());
    case canvas::ObjectType::Image:
        return apply(ed.add_image(options.value(QStringLiteral("filename")).toString().toStdString()));
    case canvas::ObjectType::Shape:
        return apply(ed.add_shape(shape));
    case canvas::ObjectType::Indicator:
        return apply(ed.add_indicator());
    case canvas::ObjectType::Clock:
        return apply(ed.add_clock());
    case canvas::ObjectType::Video:
        return apply(ed.add_video(options.value(QStringLiteral("filename")).toString().toStdString()));
    case canvas::ObjectType::Table:
        return apply(ed.add_table(options.value(QStringLiteral("rows"), 3).toInt(),
                                  options.value(QStringLiteral("columns"), 3).toInt()));
    }
    return tr("SeventhSlide cannot put a “%1” on a slide.").arg(type);
}

QString SlideObjectsSession::setText(const QString& object_id, const QString& text, bool bold,
                                     bool italic, bool underline)
{
    if (!owner_.canvas_open()) {
        return refusal::nothing_open();
    }
    const auto id = object_id.toStdString();
    if (owner_.freeform_mode() && canvas_->find_object(id) == nullptr) {
        return tr("That object is no longer on the slide.");
    }
    return apply(canvas_->set_text(id, text.toStdString(), bold, italic, underline));
}

QString SlideObjectsSession::applyTextAttrs(const QVariantMap& attrs)
{
    if (!owner_.active()) {
        return refusal::nothing_open();
    }
    if (!owner_.text_theme_mode()) {
        // A Freeform box takes its style through its markup (setText).
        return tr("Only a theme's text box takes a style for the whole box.");
    }
    return apply(canvas_->apply_text_attrs(span_attrs_from_qml(attrs)));
}

QString SlideObjectsSession::setTransition(const QString& type, int duration_ms)
{
    if (!owner_.canvas_open()) {
        return refusal::nothing_open();
    }
    const auto spec = spec_from_qml(type, duration_ms).value_or(model::Transition{});
    return apply(canvas_->set_transition(spec));
}

QVariantList SlideObjectsSession::parseRichLines(const QString& text, bool bold, bool italic,
                                                 bool underline) const
{
    auto lines = model::parse_markup_lines(text.toStdString());
    const bool styled = rich_lines_styled(lines);
    QVariantList out;
    out.reserve(static_cast<int>(lines.size()));
    for (auto& line : lines) {
        if (line.empty()) {
            model::TextSpan empty;
            empty.style.bold = styled ? false : bold;
            empty.style.italic = styled ? false : italic;
            empty.style.underline = styled ? false : underline;
            line.push_back(std::move(empty));
        } else if (!styled) {
            for (auto& sp : line) {
                sp.style.bold = bold;
                sp.style.italic = italic;
                sp.style.underline = underline;
            }
        }
        out.push_back(rich_line_to_map(line));
    }
    return out;
}

QString SlideObjectsSession::clock_text(const canvas::Object& clock) const
{
    const auto now = QDateTime::currentDateTime();
    if (clock.clock_mode == canvas::ClockMode::Timer) {
        const auto reading =
            timers_ ? timers_->read_clock(clock.clock_timer, now.toMSecsSinceEpoch()) : std::nullopt;
        return QString::fromStdString(reading ? reading->text : std::string(scene::k_sample_timer_text));
    }
    const QTime time = now.time();
    return QString::fromStdString(scene::format_wall_clock_hms(
        time.hour(), time.minute(), time.second(), clock.clock_24h, clock.clock_seconds));
}

QString SlideObjectsSession::clockText(const QVariantMap& clock) const
{
    const auto text = [&](const char* key) {
        return clock.value(QLatin1StringView(key)).toString().toStdString();
    };
    canvas::Object object;
    object.type = canvas::ObjectType::Clock;
    object.clock_mode = canvas::clock_mode_from_string(text("clock_mode"));
    object.clock_24h = clock.value(QStringLiteral("clock_24h")).toBool();
    object.clock_seconds = clock.value(QStringLiteral("clock_seconds")).toBool();
    object.clock_timer.follows = canvas::clock_follows_from_string(text("clock_follows"));
    object.clock_timer.name = text("clock_timer_name");
    object.clock_timer.at_end = canvas::clock_end_from_string(text("clock_at_end"));
    return clock_text(object);
}

namespace {

/// A timer in ``SlideObjectsSession::clockTimers``: how it is followed, and
/// its name after a slash (none for the service's start).
QString timer_choice(canvas::ClockFollows follows, const QString& name)
{
    const auto kind = QString::fromUtf8(canvas::to_string(follows));
    return follows == canvas::ClockFollows::ServiceStart ? kind : kind + QLatin1Char('/') + name;
}

}  // namespace

QString SlideObjectsSession::clockTimer() const
{
    const auto sel = selection();
    const auto follows =
        canvas::clock_follows_from_string(sel.value(QStringLiteral("clock_follows")).toString().toStdString());
    const auto name = sel.value(QStringLiteral("clock_timer_name")).toString();
    if (timers_ && follows != canvas::ClockFollows::ServiceStart) {
        // Spelled as the timer is, for the list to have it.
        const auto key = db::timer_name_key(name.toStdString());
        for (const auto& timer : timers_->timers()) {
            if (timer.service_id.has_value() == (follows == canvas::ClockFollows::Service)
                && db::timer_name_key(timer.name) == key) {
                return timer_choice(follows, QString::fromStdString(timer.name));
            }
        }
    }
    return timer_choice(follows, name);
}

QVariantList SlideObjectsSession::clockTimers() const
{
    using canvas::ClockFollows;
    QVariantList out;
    QSet<QString> listed;
    const auto add = [&](ClockFollows follows, const QString& name) {
        const auto key = timer_choice(follows, db::timer_name_key(name.toStdString()));
        if (listed.contains(key)) {
            return;
        }
        listed.insert(key);
        const auto label = follows == ClockFollows::ServiceStart ? tr("To service")
                           : follows == ClockFollows::Service    ? tr("%1 (service)").arg(name)
                                                                 : name;
        out.push_back(QVariantMap{{QStringLiteral("value"), timer_choice(follows, name)}, {QStringLiteral("label"), label}});
    };
    add(ClockFollows::ServiceStart, {});
    // A name once, however many services have a timer called that: the clock
    // finds the open one's.
    for (const auto follows : {ClockFollows::Service, ClockFollows::Library}) {
        if (timers_) {
            for (const auto& timer : timers_->timers()) {
                if (timer.service_id.has_value() == (follows == ClockFollows::Service) && !timer.name.empty()) {
                    add(follows, QString::fromStdString(timer.name));
                }
            }
        }
    }
    const auto own = clockTimer();
    if (const auto slash = own.indexOf(QLatin1Char('/')); slash >= 0 && slash + 1 < own.size()) {
        add(canvas::clock_follows_from_string(own.first(slash).toStdString()), own.sliced(slash + 1));
    }
    return out;
}

QString SlideObjectsSession::followTimer(const QString& timer)
{
    const auto slash = timer.indexOf(QLatin1Char('/'));
    beginGesture();
    auto why = setSelectedProperty(QStringLiteral("clock_follows"), slash < 0 ? timer : timer.first(slash));
    if (why.isEmpty()) {
        why = setSelectedProperty(QStringLiteral("clock_timer_name"),
                                  slash < 0 ? QString() : timer.sliced(slash + 1));
    }
    endGesture();
    return why;
}

void SlideObjectsSession::set_timers(std::shared_ptr<const session::TimerBoard> timers)
{
    timers_ = std::move(timers);
    emit clockTimersChanged();
}

QVariantMap SlideObjectsSession::selection() const
{
    if (owner_.text_theme_mode()) {
        if (const auto* el = owner_.theme_editor_.selected_item()) {
            return element_map(*el);
        }
        theme::Element fresh;
        fresh.object.fill.color = freeform::k_default_shape_fill;
        fresh.object.line.color = freeform::k_default_shape_stroke;
        return element_map(fresh);
    }
    if (const auto* obj = owner_.freeform_mode() ? owner_.freeform_.selected_item() : nullptr) {
        return object_map(*obj);
    }
    // With nothing selected, a new object's values: what the idle ribbon
    // shows. Its fill and outline are a new shape's, the only kind that has
    // them from the start.
    freeform::Object fresh;
    fresh.fill.color = freeform::k_default_shape_fill;
    fresh.line.color = freeform::k_default_shape_stroke;
    return object_map(fresh);
}

QVariantMap SlideObjectsSession::ranges() const
{
    if (owner_.text_theme_mode()) {
        const auto* el = owner_.theme_editor_.selected_item();
        return to_qvariant(theme::element_property_ranges(el ? *el : theme::Element{})).toMap();
    }
    const auto* obj = owner_.freeform_mode() ? owner_.freeform_.selected_item() : nullptr;
    return to_qvariant(freeform::object_property_ranges(obj ? *obj : freeform::Object{})).toMap();
}

bool SlideObjectsSession::hasSelection() const
{
    return !selectedIds().isEmpty();
}

QString SlideObjectsSession::selectedType() const
{
    const auto* obj = owner_.canvas_open() ? canvas_->selected_object() : nullptr;
    return obj ? QString::fromUtf8(canvas::to_string(obj->type)) : QString();
}

QVariantMap SlideObjectsSession::supports() const
{
    theme::ObjectControls can;
    bool fills = false;
    if (owner_.text_theme_mode()) {
        if (const auto* el = owner_.theme_editor_.selected_item()) {
            can = theme::object_controls(el->object.type, el->binding);
        }
    } else if (const auto* obj = owner_.freeform_mode() ? owner_.freeform_.selected_item() : nullptr) {
        can = theme::object_controls(obj->type, theme::ElementBinding::Static);
        fills = freeform::fills_with_upcoming(owner_.freeform_.document(), *obj);
    }
    return {
        {QStringLiteral("runs"), can.runs},
        {QStringLiteral("weight"), can.weight},
        {QStringLiteral("font"), can.font},
        {QStringLiteral("color"), can.color},
        {QStringLiteral("align"), can.align},
        {QStringLiteral("fit"), can.fit},
        {QStringLiteral("shape"), can.shape},
        {QStringLiteral("clock"), can.clock},
        {QStringLiteral("indicator"), can.indicator},
        {QStringLiteral("shrink"), can.fit_type},
        {QStringLiteral("grow"), can.fit_type && !fills},
        {QStringLiteral("effects"), can.effects},
        {QStringLiteral("fill"), can.fill},
        {QStringLiteral("ignore_blank"), can.ignore_blank && owner_.text_theme_mode()},
    };
}

int SlideObjectsSession::chordRoom() const
{
    const auto* obj = owner_.freeform_mode() ? owner_.freeform_.selected_item() : nullptr;
    if (obj == nullptr || obj->type != canvas::ObjectType::Text) {
        return 0;
    }
    const auto type = freeform::painted_type(*obj);
    layout::FontStyle lyric;
    lyric.family = type.font_family;
    lyric.size_px = type.font_size;
    lyric.bold = type.bold;
    lyric.italic = type.italic;
    lyric.letter_spacing = type.letter_spacing;
    return layout::chord_row_px(owner_.previews_.measurer(), lyric, obj->chords);
}

QVariantList SlideObjectsSession::build_canvas_objects() const
{
    QVariantList out;
    if (owner_.text_theme_mode()) {
        std::vector<const theme::Element*> els;
        for (const auto& el : owner_.theme_editor_.current()) {
            els.push_back(&el);
        }
        std::stable_sort(els.begin(), els.end(), [](const theme::Element* a,
                                                    const theme::Element* b) {
            return a->object.z < b->object.z;
        });
        for (const auto* el : els) {
            out.push_back(element_map(*el));
        }
        return out;
    }
    if (!owner_.freeform_mode()) {
        return out;
    }
    const auto& editor = owner_.freeform_;
    const auto* slide = editor.current_slide();
    if (!slide) {
        return out;
    }
    std::vector<const freeform::Object*> objs;
    objs.reserve(slide->objects.size());
    for (const auto& obj : slide->objects) {
        objs.push_back(&obj);
    }
    std::stable_sort(objs.begin(), objs.end(),
                     [](const freeform::Object* a, const freeform::Object* b) { return a->z < b->z; });
    const auto& doc = editor.document();
    const auto sections = doc.line_control ? freeform::cue_sections(doc.cues)
                                           : freeform::CueSections{};
    const auto* deck = editor.current_deck();
    const int slide_index = editor.slide_index();
    const int slide_count = deck ? deck->slide_count() : 0;
    const std::vector<int> empty_map;
    const auto& line_to_slide = deck ? deck->line_to_slide : empty_map;
    const int cue_index = editor.cue_index();
    for (const auto* obj : objs) {
        QVariantMap m = object_map(*obj);
        // The canvas shows what the object will read on screen, so an
        // indicator, a clock and a cue-linked text box resolve here; the
        // sidebar edits the stored text instead.
        std::string text;
        if (obj->type == freeform::ObjectType::Indicator) {
            const auto items = scene::resolve_indicator_items(
                {.codes = sections.codes,
                 .line_section = sections.cue_section,
                 .line_to_slide = line_to_slide},
                cue_index, slide_index, slide_count,
                canvas::indicator_look(*obj));
            text = scene::format_indicator_markup(items, obj->indicator_gap);
        } else if (obj->type == freeform::ObjectType::Clock) {
            text = clock_text(*obj).toStdString();
        } else if (obj->type == freeform::ObjectType::Text && obj->cue_linked && doc.line_control
                   && deck) {
            auto resolved = freeform::resolved_object_text(doc, *deck, slide_index, *obj,
                                                           owner_.previews_.measurer(), cue_index);
            text = std::move(resolved.markup);
            if (std::ranges::any_of(resolved.gaps_above, [](int gap) { return gap > 0; })) {
                QVariantList gaps;
                for (const int gap : resolved.gaps_above) {
                    gaps.push_back(gap);
                }
                m.insert(QStringLiteral("gaps_above"), gaps);
            }
            m.insert(QStringLiteral("paragraph"), to_qvariant(nlohmann::json(resolved.paragraph)));
        } else {
            text = obj->text;
        }
        m.insert(QStringLiteral("text"), QString::fromStdString(text));
        out.push_back(m);
    }
    return out;
}

QString SlideObjectsSession::apply(const freeform::EditResult& result, Touched touched)
{
    if (!result) {
        return QString::fromStdString(result.error);
    }
    owner_.after_edit(touched == Touched::Geometry);
    emit documentChanged();
    emit selectionChanged();
    return {};
}

QString SlideObjectsSession::apply_copy(const freeform::EditResult& result)
{
    if (!result) {
        return QString::fromStdString(result.error);
    }
    // The document is untouched: only what Paste would bring changed.
    emit clipboardChanged();
    return {};
}

void SlideObjectsSession::emit_all()
{
    emit documentChanged();
    emit selectionChanged();
    emit clipboardChanged();
}

// --- selection ----------------------------------------------------------

template <class Change>
void SlideObjectsSession::select_while_active(Change change)
{
    if (!canvas_->active()) {
        return;
    }
    change();
    emit selectionChanged();
}

void SlideObjectsSession::selectObject(const QString& object_id, bool additive)
{
    select_while_active([&] { canvas_->select(object_id.toStdString(), additive); });
}

void SlideObjectsSession::selectIds(const QStringList& object_ids, bool additive)
{
    select_while_active([&] { canvas_->select_ids(ids_from_list(object_ids), additive); });
}

void SlideObjectsSession::selectAll()
{
    select_while_active([&] { canvas_->select_all(); });
}

void SlideObjectsSession::clearSelection()
{
    select_while_active([&] { canvas_->clear_selection(); });
}

// --- objects ------------------------------------------------------------

QString SlideObjectsSession::deleteSelected()
{
    return apply(canvas_->delete_selected());
}

QString SlideObjectsSession::reorderSelected(CanvasOrderQml::Order order)
{
    const auto op = core_of(order, freeform::ZOrderOp::ToBack);
    if (!op) {
        return tr("That is not a way to order objects.");
    }
    return apply(canvas_->reorder_selected(*op));
}

QString SlideObjectsSession::copySelected()
{
    return apply_copy(canvas_->copy_selected());
}

QString SlideObjectsSession::paste()
{
    return apply(canvas_->paste());
}

// --- history ------------------------------------------------------------

QString SlideObjectsSession::undo()
{
    return apply(canvas_->undo());
}

QString SlideObjectsSession::redo()
{
    return apply(canvas_->redo());
}

void SlideObjectsSession::beginGesture()
{
    canvas_->begin_gesture();
    gesture_revision_ = owner_.revision();
}

void SlideObjectsSession::endGesture()
{
    canvas_->end_gesture();
    const bool edited = gesture_revision_ && owner_.revision() != *gesture_revision_;
    gesture_revision_.reset();
    // Each edit inside the gesture said so as it was made; one with none
    // says the document is as it stands.
    if (!edited) {
        owner_.after_edit(false);
        owner_.emit_document_changed();
    }
}

// --- geometry and arrangement -------------------------------------------

QString SlideObjectsSession::setGeometries(const QVariantList& geometries)
{
    return apply(canvas_->set_geometries(geometries_from_qml(geometries)), Touched::Geometry);
}

QString SlideObjectsSession::align(CanvasAlignQml::Align align)
{
    const auto to = core_of(align, canvas::Align::Bottom);
    if (!to) {
        return tr("That is not a way to align objects.");
    }
    return apply(canvas_->align_selected(*to), Touched::Geometry);
}

QString SlideObjectsSession::distribute(CanvasDistributeQml::Distribute dist)
{
    const auto along = core_of(dist, canvas::Distribute::Vertical);
    if (!along) {
        return tr("That is not a way to space objects out.");
    }
    return apply(canvas_->distribute_selected(*along), Touched::Geometry);
}

QString SlideObjectsSession::nudge(double dx, double dy)
{
    return apply(canvas_->nudge_selected(dx, dy), Touched::Geometry);
}

QString SlideObjectsSession::flip(CanvasFlipQml::Axis axis)
{
    const auto across = core_of(axis, canvas::FlipAxis::Vertical);
    if (!across) {
        return tr("That is not a way to flip an object.");
    }
    return apply(canvas_->flip_selected(*across), Touched::Geometry);
}

QString SlideObjectsSession::group()
{
    return apply(canvas_->group_selected());
}

QString SlideObjectsSession::ungroup()
{
    return apply(canvas_->ungroup_selected());
}

QString SlideObjectsSession::setLocked(bool locked)
{
    return apply(canvas_->set_selected_locked(locked));
}

QString SlideObjectsSession::setSelectedProperty(const QString& name, const QVariant& value)
{
    const auto key = name.toStdString();
    // Moving or resizing touches only where the object sits.
    const auto touched = freeform::is_geometry_property(key) ? Touched::Geometry
                                                             : Touched::Anything;
    return apply(canvas_->set_property(key, to_json(value)), touched);
}

// --- state --------------------------------------------------------------

QStringList SlideObjectsSession::selectedIds() const
{
    QStringList out;
    for (const auto& id : canvas_->selected_ids()) {
        out.push_back(QString::fromStdString(id));
    }
    return out;
}

bool SlideObjectsSession::canRaise() const
{
    return canvas_->can_reorder_selected(freeform::ZOrderOp::Forward);
}

bool SlideObjectsSession::canLower() const
{
    return canvas_->can_reorder_selected(freeform::ZOrderOp::Backward);
}

bool SlideObjectsSession::canGroup() const
{
    return canvas_->can_group_selected();
}

bool SlideObjectsSession::canUngroup() const
{
    return canvas_->can_ungroup_selected();
}

bool SlideObjectsSession::selectionLocked() const
{
    return canvas_->selection_locked();
}

bool SlideObjectsSession::canPaste() const
{
    return canvas_->can_paste();
}

}  // namespace seventhslide::app
