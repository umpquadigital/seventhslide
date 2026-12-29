// When a theme's element shows (theme/conditions.hpp), as the sidebar says
// it.

#include "slide_edit_session.hpp"

#include "qml_ids.hpp"
#include "qvariant_json.hpp"

#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/theme/conditions.hpp>
#include <seventhslide/theme/show_values.hpp>

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

namespace seventhslide::app {

namespace {

using theme::Comparison;
using theme::ValueKind;

struct ValueLabel {
    std::string_view name;
    const char* label;
};

constexpr ValueLabel k_value_labels[] = {
    {"current-verse", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Current verse")},
    {"current-verse-num", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Verse number")},
    {"current-verse-type", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Verse type")},
    {"current-verse-plays", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Times played")},
    {"next-verse", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Next verse")},
    {"next-verse-num", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Next verse number")},
    {"next-verse-type", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Next verse type")},
    {"slide-num", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Slide number")},
    {"slide-count", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Slide count")},
    {"last-slide", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Last slide")},
    {"song-title", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Song title")},
    {"authors", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Authors")},
    {"words-by", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Words by")},
    {"music-by", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Music by")},
    {"key", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Key")},
    {"capo", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Capo")},
    {"meter", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Meter")},
    {"topics", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Topics")},
    {"copyright", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Copyright")},
    {"shows-copyright", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Copyright on screen")},
    {"ccli-number", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "CCLI number")},
    {"songbooks", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Songbooks")},
    {"reference", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Reference")},
    {"book", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Book")},
    {"chapter", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Chapter")},
    {"verse-start", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "First verse")},
    {"verse-end", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Last verse")},
    {"version", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Version")},
    {"media-title", QT_TRANSLATE_NOOP("seventhslide::app::SlideThemeSession", "Media title")},
};

/// ``name`` as the picker calls it: itself for one the picker does not have.
[[nodiscard]] QString value_label(std::string_view name)
{
    if (name.empty()) {
        return SlideThemeSession::tr("Unreadable condition");
    }
    const auto known = std::ranges::find(k_value_labels, name, &ValueLabel::name);
    if (known != std::end(k_value_labels)) {
        return SlideThemeSession::tr(known->label);
    }
    // A songbook's, by the book's own name.
    for (const auto token : layout::k_songbook_variables) {
        const auto prefix = layout::songbook_token(token, {});
        if (name.starts_with(prefix)) {
            const auto book = QString::fromUtf8(name.substr(prefix.size()));
            return (token == "tune" ? SlideThemeSession::tr("%1 tune") : SlideThemeSession::tr("%1 number"))
                .arg(book);
        }
    }
    return QString::fromUtf8(name);
}

[[nodiscard]] QString comparison_label(Comparison comparison, ValueKind kind)
{
    switch (comparison) {
    case Comparison::Is:
        return SlideThemeSession::tr("is");
    case Comparison::IsNot:
        return SlideThemeSession::tr("is not");
    case Comparison::More:
        return SlideThemeSession::tr("is more than");
    case Comparison::Less:
        return SlideThemeSession::tr("is less than");
    case Comparison::Contains:
        return SlideThemeSession::tr("contains");
    case Comparison::Empty:
        return kind == ValueKind::YesNo ? SlideThemeSession::tr("is no") : SlideThemeSession::tr("is empty");
    case Comparison::NotEmpty:
        return kind == ValueKind::YesNo ? SlideThemeSession::tr("is yes") : SlideThemeSession::tr("has a value");
    }
    return {};
}

}  // namespace

int SlideThemeSession::maxConditions()
{
    return static_cast<int>(theme::k_max_conditions);
}

QVariantList SlideThemeSession::conditionValues(const QString& context, const QStringList& songbooks) const
{
    if (!owner_.text_theme_mode()) {
        return {};
    }
    QVariantList out;
    const auto ctx = theme::from_string<theme::ElementContext>(context.toStdString());
    for (const auto& name : theme::condition_values(ctx, ids_from_list(songbooks))) {
        out.push_back(QVariantMap{{QStringLiteral("value"), QString::fromStdString(name)},
                                  {QStringLiteral("label"), value_label(name)}});
    }
    return out;
}

QVariantMap SlideThemeSession::conditionValue(const QString& name, const QString& compare)
{
    const auto key = name.toStdString();
    const auto kind = theme::value_kind(key);
    auto comparisons = theme::comparisons_for(kind);
    const auto now = theme::from_string<Comparison>(compare.toStdString());
    if (std::ranges::find(comparisons, now) == comparisons.end()) {
        comparisons.push_back(now);
    }
    QVariantList options;
    for (const auto comparison : comparisons) {
        options.push_back(QVariantMap{{QStringLiteral("value"), QString::fromUtf8(theme::to_string(comparison))},
                                      {QStringLiteral("label"), comparison_label(comparison, kind)},
                                      {QStringLiteral("withText"), theme::compares_with_text(comparison)}});
    }
    QVariantList choices;
    if (kind == ValueKind::VerseType) {
        for (const auto& type : parse::k_verse_types) {
            const auto label = QString::fromUtf8(type.name);
            choices.push_back(QVariantMap{{QStringLiteral("value"), label}, {QStringLiteral("label"), label}});
        }
    }
    return {{QStringLiteral("label"), value_label(key)},
            {QStringLiteral("range"), kind == ValueKind::Number
                                          ? to_qvariant(nlohmann::json(theme::k_compared_range))
                                          : QVariant()},
            {QStringLiteral("choices"), choices},
            {QStringLiteral("comparisons"), options},
            {QStringLiteral("first"), QString::fromUtf8(theme::first_compared_with(kind))}};
}

QVariantMap SlideThemeSession::newCondition(const QString& name)
{
    const auto made = theme::conditions_to_json({.list = {theme::new_condition(name.toStdString())}});
    return to_qvariant(made.at("list").at(0)).toMap();
}

}  // namespace seventhslide::app
