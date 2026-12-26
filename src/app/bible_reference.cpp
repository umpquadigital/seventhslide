#include "bible_reference.hpp"

#include <seventhslide/parse/bible.hpp>

namespace seventhslide::app {
namespace {

/// What may follow a reference's book: its numbers' marks and spaces.
[[nodiscard]] bool is_reference_mark(QChar c)
{
    return c == QLatin1Char(':') || c == QLatin1Char('.') || c == QLatin1Char('-') || c.isSpace();
}

[[nodiscard]] bool is_ascii_digit(QChar c)
{
    return c >= QLatin1Char('0') && c <= QLatin1Char('9');
}

}  // namespace

QString bible_book_token(const QString& typed)
{
    QString s = typed.trimmed();
    while (!s.isEmpty() && is_reference_mark(s.back())) {
        s.chop(1);
    }
    // Back over the numbers and marks the text ends with, once however long it
    // is: the book ends before the first of those numbers that follows a space.
    qsizetype end = s.size();
    for (qsizetype i = s.size() - 1;
         i > 0 && (is_ascii_digit(s.at(i)) || is_reference_mark(s.at(i))); --i) {
        if (is_ascii_digit(s.at(i)) && s.at(i - 1).isSpace()) {
            end = i;
        }
    }
    return s.left(end).trimmed();
}

QString with_bible_book(const QString& typed, const QString& book)
{
    const QString token = bible_book_token(typed);
    QString rest;
    if (!token.isEmpty()) {
        // The book part is where the trimmed reference starts.
        rest = typed.trimmed().mid(token.size());
        qsizetype marks = 0;
        while (marks < rest.size() && is_reference_mark(rest.at(marks))) {
            ++marks;
        }
        rest = rest.mid(marks).trimmed();
    }
    return book + QLatin1Char(' ') + rest;
}

QStringList bible_book_suggestions(const std::vector<std::string>& books, const QString& typed)
{
    const QString token = bible_book_token(typed);
    QStringList out;
    for (const auto& book : parse::suggest_bible_books(books, token.toStdString())) {
        out.push_back(QString::fromStdString(book));
        if (out.size() >= k_max_bible_book_suggestions) {
            break;
        }
    }
    if (out.size() == 1 && out.front().compare(token, Qt::CaseInsensitive) == 0) {
        out.clear();
    }
    return out;
}

}  // namespace seventhslide::app
