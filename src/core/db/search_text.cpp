#include "seventhslide/db/search_text.hpp"

namespace seventhslide::db {

QString search_fold(const QString& text)
{
    const QString decomposed = text.normalized(QString::NormalizationForm_KD);
    QString out;
    out.reserve(decomposed.size());
    bool space = false;
    // By character: one beyond the basic plane is two QChars, neither a letter.
    for (const char32_t ch : decomposed.toUcs4()) {
        if (QChar::isMark(ch)) {
            continue;
        }
        if (QChar::isLetterOrNumber(ch)) {
            if (space && !out.isEmpty()) {
                out.append(QLatin1Char(' '));
            }
            space = false;
            out.append(QChar::fromUcs4(QChar::toLower(ch)));
        } else if (QChar::isSpace(ch) || QChar::category(ch) == QChar::Punctuation_Dash
                   || ch == U'/') {
            space = true;
        }
    }
    return out;
}

SearchQuery::SearchQuery(const QString& text)
    : typed_(text.trimmed())
    , folded_(search_fold(typed_))
{
}

SearchQuery::SearchQuery(std::string_view text)
    : SearchQuery(QString::fromUtf8(text))
{
}

bool SearchQuery::matches(const QString& text) const
{
    if (empty()) {
        return true;
    }
    return matches(text, folded_.isEmpty() ? QString() : search_fold(text));
}

bool SearchQuery::matches(std::string_view text) const
{
    if (empty()) {
        return true;
    }
    return matches(QString::fromUtf8(text));
}

bool SearchQuery::matches(const QString& text, const QString& folded) const
{
    return empty() || text.contains(typed_, Qt::CaseInsensitive)
           || (!folded_.isEmpty() && folded.contains(folded_));
}

QCollator name_collator_for(const QLocale& locale)
{
    QCollator made(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
    made.setCaseSensitivity(Qt::CaseInsensitive);
    made.setNumericMode(true);
    return made;
}

const QCollator& name_collator()
{
    static const QCollator c = name_collator_for(QLocale());
    return c;
}

}  // namespace seventhslide::db
