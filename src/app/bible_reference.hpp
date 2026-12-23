#pragma once

// A Bible reference while it is being typed (``1 Cor 13:4``): which part of
// it is the book, the books to offer for that part, and the reference with a
// picked book in its place. The Bibles tab (BibleLibraryController) and the
// web remote (SessionRemoteBridge) both call these. Text is compared as people
// read it: any space, any letter's case.

#include <QString>
#include <QStringList>

#include <string>
#include <vector>

namespace seventhslide::app {

/// The most books ``bible_book_suggestions`` offers.
inline constexpr qsizetype k_max_bible_book_suggestions = 12;

/// The book part of a reference being typed: ``1 Cor 13:4`` -> ``1 Cor``.
/// The book is what comes before the first spaces that are followed by a
/// number and then only numbers, spaces, ``:``, ``.`` and ``-``; a trailing
/// ``:``, ``.``, ``-`` or space is not part of it. Trimmed; the whole
/// reference when no number follows the book.
[[nodiscard]] QString bible_book_token(const QString& typed);

/// The reference ``typed`` with ``book`` in place of its book part
/// (``bible_book_token``), keeping the chapter and verse: ``1 Cor 13:4`` and
/// ``1 Corinthians`` give ``1 Corinthians 13:4``. With nothing after the
/// book, ``book`` and a space, ready for the chapter.
[[nodiscard]] QString with_bible_book(const QString& typed, const QString& book);

/// The books of ``books`` (a Bible's, in its order) to offer for the
/// reference being typed: those parse::suggest_bible_books finds for its book
/// part, at most ``k_max_bible_book_suggestions``. None when the only one is
/// the book already typed in full.
[[nodiscard]] QStringList bible_book_suggestions(const std::vector<std::string>& books,
                                                 const QString& typed);

}  // namespace seventhslide::app
