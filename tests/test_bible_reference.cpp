// A Bible reference while it is typed: its book part, the books offered for
// it, and a picked book in its place (bible_reference.hpp), the rules the
// Bibles tab and the web remote both go by.

#include <catch2/catch_test_macros.hpp>

#include "bible_reference.hpp"

#include <QString>
#include <QStringList>

#include <chrono>
#include <string>
#include <vector>

using seventhslide::app::bible_book_suggestions;
using seventhslide::app::bible_book_token;
using seventhslide::app::with_bible_book;

TEST_CASE("A typed reference's book is what comes before its numbers", "[app][bible]")
{
    CHECK(bible_book_token(QStringLiteral("1 Cor 13:4")) == QStringLiteral("1 Cor"));
    CHECK(bible_book_token(QStringLiteral("1 Cor")) == QStringLiteral("1 Cor"));
    CHECK(bible_book_token(QStringLiteral("1")) == QStringLiteral("1"));
    CHECK(bible_book_token(QStringLiteral("1 13")) == QStringLiteral("1"));
    CHECK(bible_book_token(QStringLiteral("John 3:")) == QStringLiteral("John"));
    CHECK(bible_book_token(QStringLiteral("John 3:16-18")) == QStringLiteral("John"));
    CHECK(bible_book_token(QStringLiteral("John 3.16")) == QStringLiteral("John"));
    CHECK(bible_book_token(QStringLiteral("  Ps 23 - ")) == QStringLiteral("Ps"));
    CHECK(bible_book_token(QStringLiteral("Song of Songs  2")) == QStringLiteral("Song of Songs"));
    CHECK(bible_book_token(QStringLiteral("Ps 23 a")) == QStringLiteral("Ps 23 a"));
    CHECK(bible_book_token(QStringLiteral("Rom:")) == QStringLiteral("Rom"));
    CHECK(bible_book_token(QStringLiteral("John 3 16")) == QStringLiteral("John"));
    CHECK(bible_book_token(QStringLiteral("John : 3")) == QStringLiteral("John :"));
    // Any space: a phone's keyboard may type a no-break one.
    CHECK(bible_book_token(QStringLiteral("John 3:16")) == QStringLiteral("John"));
    CHECK(bible_book_token(QString()).isEmpty());
    CHECK(bible_book_token(QStringLiteral("  ")).isEmpty());
}

TEST_CASE("A reference of any length is read in time", "[app][bible]")
{
    // From a remote, or pasted into the Bibles tab. A reader that starts again
    // at every space takes many times longer than this allows.
    constexpr qsizetype k_run = 200000;
    const QString spaces = QLatin1Char('J') + QString(k_run, QLatin1Char(' ')) + QLatin1Char('o');
    const QString numbers = QStringLiteral("1 ").repeated(k_run / 2) + QLatin1Char('x');
    const auto start = std::chrono::steady_clock::now();
    for (const auto& text : {spaces, numbers}) {
        const bool whole = bible_book_token(text) == text;
        CHECK(whole);
        CHECK(with_bible_book(text, QStringLiteral("John")) == QStringLiteral("John "));
    }
    CHECK(bible_book_suggestions({"Joel", "John"}, spaces).size() == 2);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}

TEST_CASE("A picked book takes the typed book's place and keeps the chapter and verse", "[app][bible]")
{
    CHECK(with_bible_book(QStringLiteral("1 Cor 13:4"), QStringLiteral("1 Corinthians"))
          == QStringLiteral("1 Corinthians 13:4"));
    CHECK(with_bible_book(QStringLiteral("  jn 3:16 "), QStringLiteral("John")) == QStringLiteral("John 3:16"));
    CHECK(with_bible_book(QStringLiteral("John 3:"), QStringLiteral("John")) == QStringLiteral("John 3:"));
    CHECK(with_bible_book(QStringLiteral("Reve"), QStringLiteral("Revelation")) == QStringLiteral("Revelation "));
    CHECK(with_bible_book(QStringLiteral("Rom:"), QStringLiteral("Romans")) == QStringLiteral("Romans "));
    CHECK(with_bible_book(QString(), QStringLiteral("Genesis")) == QStringLiteral("Genesis "));
    CHECK(with_bible_book(QStringLiteral("Ps 23 a"), QStringLiteral("Psalms")) == QStringLiteral("Psalms "));
}

TEST_CASE("The books offered for a typed reference leave out one already typed in full", "[app][bible]")
{
    const std::vector<std::string> books{"Genesis", "Job",  "Psalms",     "Joel",
                                         "Jonah",   "John", "Revelation", "\xC3\x89sa\xC3\xAF" "e"};
    CHECK(bible_book_suggestions(books, QStringLiteral("Reve 3")) == QStringList{QStringLiteral("Revelation")});
    CHECK(bible_book_suggestions(books, QStringLiteral("revelation")).isEmpty());
    CHECK(bible_book_suggestions(books, QStringLiteral("Revelation 3:")).isEmpty());
    CHECK(bible_book_suggestions(books, QString()).isEmpty());
    CHECK(bible_book_suggestions(books, QStringLiteral("Jo 3:16")).size() == 4);
    // In any letter's case, not only English's.
    CHECK(bible_book_suggestions(books, QStringLiteral("ésaïe")).isEmpty());

    // In any script.
    const std::vector<std::string> russian{"Бытие", "1 Царств", "1 Паралипоменон"};
    CHECK(bible_book_suggestions(russian, QStringLiteral("Быт 1:")) == QStringList{QStringLiteral("Бытие")});
    CHECK(bible_book_suggestions(russian, QStringLiteral("1 Пар")) == QStringList{QStringLiteral("1 Паралипоменон")});
    CHECK(bible_book_suggestions(russian, QStringLiteral("бытие")).isEmpty());

    // However many books a prefix fits, a few are offered.
    std::vector<std::string> many;
    for (int i = 1; i <= 20; ++i) {
        many.push_back("Book " + std::to_string(i));
    }
    CHECK(bible_book_suggestions(many, QStringLiteral("Bo")).size()
          == seventhslide::app::k_max_bible_book_suggestions);
}
