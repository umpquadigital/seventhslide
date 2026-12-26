#pragma once

// QML facade over the in-canvas rich-text rules. The slide editor keeps one for
// the box being typed into, and draws the other boxes' text with it too.

#include <seventhslide/model/rich_text.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <vector>

Q_MOC_INCLUDE("font_controller.hpp")

namespace seventhslide::app {

/// Run attributes from a QML ribbon map (``bold``, ``scalePct``, ``fontFamily``,
/// ...). Keys that are absent stay unset, so only what the ribbon changed applies.
[[nodiscard]] model::SpanAttrs span_attrs_from_qml(const QVariantMap& m);

/// ``spans`` as Text.StyledText: the words as they are, a tag typed in them too,
/// with their bold, italic and underline.
[[nodiscard]] QString styled_text(const model::RichLine& spans);

class FontController;

class CanvasRichEdit : public QObject {
    Q_OBJECT
    QML_ELEMENT
    /// Draws a family as slides do. Without one, by the family's own name.
    Q_PROPERTY(seventhslide::app::FontController* fonts MEMBER fonts_)
    Q_PROPERTY(QString plain READ plain)
public:
    [[nodiscard]] QString plain() const;

    Q_INVOKABLE void loadMarkup(const QString& text, bool bold, bool italic, bool underline);
    Q_INVOKABLE void reconcile(const QString& plain);
    Q_INVOKABLE void applySelection(int start, int end, const QVariantMap& attrs);
    Q_INVOKABLE void applyAll(const QVariantMap& attrs);
    /// A paragraph's own settings on each one the range touches (the caret's
    /// when ``start`` is ``end``): ``align``, ``before``, ``after``, ``indent``
    /// in px at ``boxFontSize``, ``lineHeight`` as a multiple.
    Q_INVOKABLE void applyParagraph(int start, int end, const QVariantMap& attrs, int boxFontSize);
    Q_INVOKABLE [[nodiscard]] QVariantMap styleAt(int offset, int boxFontSize,
                                                  const QString& defaultColor,
                                                  const QString& defaultFamily) const;
    /// The text being edited as the stage draws it, in ``box``'s type.
    Q_INVOKABLE [[nodiscard]] QString html(const QVariantMap& box, qreal scale) const;
    /// ``text`` (markup), in a box of these flags, drawn the same way.
    Q_INVOKABLE [[nodiscard]] QString htmlFor(const QString& text, bool bold, bool italic, bool underline,
                                              const QVariantMap& box, qreal scale) const;
    /// ``text`` (markup) as Text.StyledText (``styled_text``), each of its lines on its own.
    Q_INVOKABLE [[nodiscard]] static QString styledText(const QString& text);
    Q_INVOKABLE [[nodiscard]] QString markup() const;
    Q_INVOKABLE [[nodiscard]] QVariantMap objectFlags() const;

private:
    void set_lines(std::vector<model::RichLine> lines);
    [[nodiscard]] QString html_of(const std::vector<model::RichLine>& lines, const QVariantMap& box,
                                  qreal scale) const;

    /// Never empty, and no line without a run.
    std::vector<model::RichLine> lines_{model::RichLine{model::TextSpan{}}};
    FontController* fonts_ = nullptr;
};

} // namespace seventhslide::app
