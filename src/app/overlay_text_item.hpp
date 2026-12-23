#pragma once

// QML: OverlayTextItem - markup laid out and painted the way an output paints
// a text box (layout::lay_out_overlay, render::paint_overlay_box), chords
// included. The slide editor's stage draws a slide's text box with it while
// the box is not being edited: QML's rich text has no way to put chords over
// words. The session's fonts and measurer lay it out and paint it.

#include "session_bound_item.hpp"

#include <seventhslide/canvas/box.hpp>
#include <seventhslide/layout/chords.hpp>

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class OverlayTextItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// Inline markup, ``[chord]`` markers and all.
    Q_PROPERTY(QString markup MEMBER markup_ NOTIFY textChanged)
    /// Item px per design px: the box is laid out at design size and drawn
    /// scaled, so it wraps exactly as the output does.
    Q_PROPERTY(qreal designScale MEMBER design_scale_ NOTIFY textChanged)
    // The box's type, in design px (see canvas::BoxType).
    Q_PROPERTY(QString fontFamily MEMBER font_family_ NOTIFY textChanged)
    Q_PROPERTY(int fontSize MEMBER font_size_ NOTIFY textChanged)
    Q_PROPERTY(QString fontColor MEMBER font_color_ NOTIFY textChanged)
    Q_PROPERTY(bool bold MEMBER bold_ NOTIFY textChanged)
    Q_PROPERTY(bool italic MEMBER italic_ NOTIFY textChanged)
    Q_PROPERTY(bool underline MEMBER underline_ NOTIFY textChanged)
    Q_PROPERTY(QString textAlign MEMBER text_align_ NOTIFY textChanged)
    Q_PROPERTY(QString verticalAlign MEMBER vertical_align_ NOTIFY textChanged)
    Q_PROPERTY(qreal lineHeight MEMBER line_height_ NOTIFY textChanged)
    Q_PROPERTY(int lineGap MEMBER line_gap_ NOTIFY textChanged)
    /// Room above each line, in design pixels: what a linked box's text does not hold.
    Q_PROPERTY(QVariantList gapsAbove MEMBER gaps_above_ NOTIFY textChanged)
    Q_PROPERTY(qreal letterSpacing MEMBER letter_spacing_ NOTIFY textChanged)
    /// none | upper | lower (canvas::TextCase's stored names).
    Q_PROPERTY(QString textCase MEMBER text_case_ NOTIFY textChanged)
    // Chords: shown over their words when on, in this style.
    Q_PROPERTY(bool showChords MEMBER show_chords_ NOTIFY textChanged)
    Q_PROPERTY(int chordSizePct MEMBER chord_size_pct_ NOTIFY textChanged)
    Q_PROPERTY(int chordGapPct MEMBER chord_gap_pct_ NOTIFY textChanged)
    Q_PROPERTY(QString chordColor MEMBER chord_color_ NOTIFY textChanged)
    /// The effects on the words (an outline, a text shadow), as the selection
    /// map carries them (``effects``: canvas::Effects' stored form).
    Q_PROPERTY(QVariantMap effects MEMBER effects_ NOTIFY textChanged)
    /// The box's paragraphs (bullets, spacing, indent, margins, fitting), as
    /// the selection map carries them (``paragraph``: canvas::Paragraph's
    /// stored form).
    Q_PROPERTY(QVariantMap paragraph MEMBER paragraph_ NOTIFY textChanged)
    /// Item px the box is inset inside this item: room for the words' shadow,
    /// which a painted item clips at its own bounds.
    Q_PROPERTY(qreal padding MEMBER padding_ NOTIFY textChanged)

public:
    explicit OverlayTextItem(QQuickItem* parent = nullptr);

    void paint(QPainter* painter) override;

signals:
    void textChanged();

private:
    QString markup_;
    qreal design_scale_ = 1.0;
    QString font_family_;
    int font_size_ = canvas::k_default_font_size;
    QString font_color_ = QString::fromUtf8(canvas::k_default_font_color);
    bool bold_ = false;
    bool italic_ = false;
    bool underline_ = false;
    QString text_align_ = QStringLiteral("center");
    QString vertical_align_ = QStringLiteral("middle");
    qreal line_height_ = canvas::k_default_line_height;
    int line_gap_ = 0;
    QVariantList gaps_above_;
    qreal letter_spacing_ = 0.0;
    QString text_case_ = QStringLiteral("none");
    bool show_chords_ = false;
    int chord_size_pct_ = layout::k_default_chord_size_pct;
    int chord_gap_pct_ = layout::k_default_chord_gap_pct;
    QString chord_color_ = QString::fromUtf8(layout::k_default_chord_color);
    QVariantMap effects_;
    qreal padding_ = 0.0;
    QVariantMap paragraph_;
};

}  // namespace seventhslide::app
