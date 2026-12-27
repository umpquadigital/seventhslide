// The song editor's content rules come from C++ (SongText), the same ones a
// save and the slides go by, not from JavaScript copies of them.

#include <catch2/catch_test_macros.hpp>

#include "row_values.hpp"
#include "song_text.hpp"

#include <seventhslide/model/author.hpp>
#include <seventhslide/util/word_list.hpp>

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>
#include <initializer_list>
#include <iterator>

using seventhslide::app::SongText;
using seventhslide::test::values_of;

TEST_CASE("SongText: the next theme chip is the lowest number free", "[app][songtext]")
{
    CHECK(SongText::next_theme_code({}) == QStringLiteral("TH1"));
    CHECK(SongText::next_theme_code({QStringLiteral("V1"), QStringLiteral("TH1"), QStringLiteral("C1")})
          == QStringLiteral("TH2"));
    // Any case; a gap is filled first; a title chip (T1) or a verse is not one.
    CHECK(SongText::next_theme_code({QStringLiteral("th1"), QStringLiteral("TH3"), QStringLiteral("T2")})
          == QStringLiteral("TH2"));
    CHECK(SongText::next_theme_code({QStringLiteral("THX"), QStringLiteral("TH")}) == QStringLiteral("TH1"));
}

TEST_CASE("SongText: a chord on the first line, and a forced break that is not one", "[app][songtext]")
{
    CHECK(SongText::firstLineHasChord(QStringLiteral("[G]Amazing grace\nhow sweet")));
    CHECK_FALSE(SongText::firstLineHasChord(QStringLiteral("Amazing grace\n[G]how sweet")));
    CHECK_FALSE(SongText::firstLineHasChord(QStringLiteral("[---][---]Amazing grace")));
    CHECK(SongText::firstLineHasChord(QStringLiteral("[---][---]Amazing [D]grace")));
    CHECK_FALSE(SongText::firstLineHasChord(QString()));
}

TEST_CASE("SongText: a chord's label shows the signs of its notes only", "[app][songtext]")
{
    CHECK(SongText::chordLabel(QStringLiteral("F#m7/C#")) == QStringLiteral("F♯m7/C♯"));
    CHECK(SongText::chordLabel(QStringLiteral("Bb")) == QStringLiteral("B♭"));
    CHECK(SongText::chordLabel(QStringLiteral("break")) == QStringLiteral("break"));
}

TEST_CASE("SongText: a topic is added as a save would store it", "[app][songtext]")
{
    const QStringList topics{QStringLiteral("Grace"), QStringLiteral("Easter")};
    CHECK(SongText::withTopic(topics, QStringLiteral("  Holy   Week "))
          == QStringList{QStringLiteral("Grace"), QStringLiteral("Easter"), QStringLiteral("Holy Week")});
    // Already there, in another case: nothing changes.
    CHECK(SongText::withTopic(topics, QStringLiteral("grace")) == topics);
    CHECK(SongText::withTopic(topics, QStringLiteral("   ")) == topics);

    // No more than a song may have.
    QStringList full;
    for (std::size_t i = 0; i < seventhslide::util::k_max_list_words; ++i) {
        full.push_back(QStringLiteral("Topic %1").arg(i));
    }
    CHECK(SongText::withTopic(full, QStringLiteral("One more")) == full);
}

TEST_CASE("SongText: a theme change's Previous is what the change before it played with",
          "[app][songtext]")
{
    const auto song_pick = [](QVariantMap pick) {
        return QVariantMap{{QStringLiteral("out-main"), QVariantMap{{QStringLiteral("song"), pick}}}};
    };
    const QVariantMap chips{
        {QStringLiteral("TH1"),
         song_pick({{QStringLiteral("theme"), QStringLiteral("t-a")},
                    {QStringLiteral("bg"), QStringLiteral("b-a")}})},
        {QStringLiteral("TH2"), song_pick({{QStringLiteral("theme"), QStringLiteral("t-b")}})},
        {QStringLiteral("TH3"), song_pick({{QStringLiteral("bg"), SongText::inheritAboveId()}})},
    };
    const QStringList order{QStringLiteral("TH1"), QStringLiteral("V1"), QStringLiteral("TH2"),
                            QStringLiteral("C1"),  QStringLiteral("TH3"), QStringLiteral("V2"),
                            QStringLiteral("TH1"), QStringLiteral("C1")};

    CHECK(SongText::previousThemeMap(chips, order, 0).isEmpty());
    CHECK(SongText::previousThemeMap(chips, order, 2)
          == song_pick({{QStringLiteral("theme"), QStringLiteral("t-a")},
                        {QStringLiteral("bg"), QStringLiteral("b-a")}}));
    CHECK(SongText::previousThemeMap(chips, order, 4)
          == song_pick({{QStringLiteral("theme"), QStringLiteral("t-b")},
                        {QStringLiteral("bg"), QStringLiteral("b-a")}}));
    // TH1 again, after TH3's Above: where a chip plays decides its Previous.
    CHECK(SongText::previousThemeMap(chips, order, 6)
          == song_pick({{QStringLiteral("theme"), QStringLiteral("t-b")}}));
    // A place outside the order has no change before it.
    CHECK(SongText::previousThemeMap(chips, order, -1).isEmpty());
    CHECK(SongText::previousThemeMap(chips, order, 8).isEmpty());
}

namespace {

QVariantMap verse(const char* label, const char* content)
{
    return {{QStringLiteral("label"), QString::fromUtf8(label)},
            {QStringLiteral("content"), QString::fromUtf8(content)}};
}

}  // namespace

TEST_CASE("SongText: lettered sections are the one verse they play as", "[app][songtext]")
{
    CHECK(SongText::verses(QStringLiteral("---[Verse:1a]---\nOne\n---[verse:1b]---\nTwo\n"))
          == QVariantList{verse("Verse:1", "One\n[---][---]\nTwo")});
}

TEST_CASE("SongText: a verse given another's number swaps with it, and the order follows",
          "[app][songtext]")
{
    const QVariantList verses{verse("Verse:1", "one"), verse("Verse:2", "two"), verse("Chorus:1", "c")};
    const QStringList order{QStringLiteral("V1"), QStringLiteral("C1"), QStringLiteral("v2")};
    const auto r = SongText::renumberVerse(verses, order, 0, QStringLiteral("Verse"), 2);
    REQUIRE(r.value(QStringLiteral("changed")).toBool());
    CHECK(values_of(r.value(QStringLiteral("verses")).toList(), "label")
          == QStringList{QStringLiteral("Verse:2"), QStringLiteral("Verse:1"), QStringLiteral("Chorus:1")});
    CHECK(r.value(QStringLiteral("verses")).toList().at(0).toMap().value(QStringLiteral("content"))
          == QStringLiteral("one"));
    CHECK(r.value(QStringLiteral("order")).toStringList()
          == QStringList{QStringLiteral("V2"), QStringLiteral("C1"), QStringLiteral("V1")});
}

TEST_CASE("SongText: a verse given a number another type has takes the next free one",
          "[app][songtext]")
{
    const QVariantList verses{verse("Verse:1", "one"), verse("Chorus:1", "c"), verse("Chorus:2", "d")};
    const QStringList order{QStringLiteral("V1"), QStringLiteral("C1")};
    // Verse 1 made Chorus 1: Chorus 1 and 2 are taken, so it is Chorus 3.
    const auto r = SongText::renumberVerse(verses, order, 0, QStringLiteral("Chorus"), 1);
    REQUIRE(r.value(QStringLiteral("changed")).toBool());
    CHECK(values_of(r.value(QStringLiteral("verses")).toList(), "label")
          == QStringList{QStringLiteral("Chorus:3"), QStringLiteral("Chorus:1"), QStringLiteral("Chorus:2")});
    CHECK(r.value(QStringLiteral("order")).toStringList()
          == QStringList{QStringLiteral("C3"), QStringLiteral("C1")});

    // A number past the last is the last; the same label again changes nothing.
    const auto past = SongText::renumberVerse(verses, order, 0, QStringLiteral("Verse"), 500);
    CHECK(values_of(past.value(QStringLiteral("verses")).toList(), "label").at(0)
          == QStringLiteral("Verse:%1").arg(SongText::maxVerseNumber()));
    CHECK_FALSE(SongText::renumberVerse(verses, order, 0, QStringLiteral("Verse"), 1)
                    .value(QStringLiteral("changed"))
                    .toBool());
    CHECK_FALSE(SongText::renumberVerse(verses, order, 7, QStringLiteral("Verse"), 2)
                    .value(QStringLiteral("changed"))
                    .toBool());
}

TEST_CASE("SongText: with every number of a type taken, a verse is not given that type",
          "[app][songtext]")
{
    QVariantList verses{verse("Verse:1", "one")};
    for (int n = 1; n <= SongText::maxVerseNumber(); ++n) {
        verses.push_back(verse(QStringLiteral("Bridge:%1").arg(n).toUtf8().constData(), ""));
    }
    const auto r = SongText::renumberVerse(verses, {}, 0, QStringLiteral("Bridge"), 1);
    CHECK_FALSE(r.value(QStringLiteral("changed")).toBool());
    CHECK(r.value(QStringLiteral("error")).toString()
          == QStringLiteral("Every Bridge number up to 99 is taken."));
}

TEST_CASE("SongText: a stored theme map is read as the editor's arrangements", "[app][songtext]")
{
    const QVariantMap chip{{QStringLiteral("out-1"), QVariantMap{{QStringLiteral("text"), 7}}}};
    const QVariantMap stored{
        {QStringLiteral("active"), QStringLiteral("a2")},
        {QStringLiteral("arrangements"),
         QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("a1")},
                                  {QStringLiteral("name"), QString()},
                                  {QStringLiteral("order"), QStringLiteral("V1 TH1 C1")},
                                  {QStringLiteral("chips"), QVariantMap{{QStringLiteral("th1"), chip},
                                                                        {QStringLiteral("V1"), chip}}}},
                      QVariantMap{{QStringLiteral("id"), QStringLiteral("a2")},
                                  {QStringLiteral("name"), QStringLiteral("Short")},
                                  {QStringLiteral("order"), QStringLiteral("V1")},
                                  {QStringLiteral("chips"), QVariantMap{}}}}}};
    const auto unpacked = SongText::unpackThemeMap(stored, QStringLiteral("V1 V2"));
    CHECK(unpacked.value(QStringLiteral("active")) == QStringLiteral("a2"));
    const auto arrangements = unpacked.value(QStringLiteral("arrangements")).toList();
    REQUIRE(arrangements.size() == 2);
    const auto first = arrangements.at(0).toMap();
    CHECK(first.value(QStringLiteral("name")) == SongText::defaultArrangementName());
    CHECK(first.value(QStringLiteral("order")) == QStringLiteral("V1 TH1 C1"));
    CHECK(first.value(QStringLiteral("chips")).toMap() == QVariantMap{{QStringLiteral("TH1"), chip}});
    CHECK(arrangements.at(1).toMap().value(QStringLiteral("name")) == QStringLiteral("Short"));

    // A song with no themes of its own: one arrangement playing its order.
    const auto plain = SongText::unpackThemeMap({}, QStringLiteral("V1 V2"));
    CHECK(plain.value(QStringLiteral("active")) == QStringLiteral("a1"));
    const auto only = plain.value(QStringLiteral("arrangements")).toList();
    REQUIRE(only.size() == 1);
    CHECK(only.at(0).toMap().value(QStringLiteral("id")) == QStringLiteral("a1"));
    CHECK(only.at(0).toMap().value(QStringLiteral("order")) == QStringLiteral("V1 V2"));
    CHECK(only.at(0).toMap().value(QStringLiteral("name")) == SongText::defaultArrangementName());
}

TEST_CASE("SongText: a new arrangement takes the lowest id free", "[app][songtext]")
{
    const auto with_ids = [](std::initializer_list<const char*> ids) {
        QVariantList out;
        for (const char* id : ids) {
            out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromUtf8(id)}});
        }
        return out;
    };
    CHECK(SongText::nextArrangementId({}) == QStringLiteral("a1"));
    CHECK(SongText::nextArrangementId(with_ids({"a1", "a3"})) == QStringLiteral("a2"));
    CHECK(SongText::nextArrangementId(with_ids({"a2", "a1"})) == QStringLiteral("a3"));
}

TEST_CASE("SongText: the credits an author can be given are the stored roles, in order",
          "[app][songtext]")
{
    const auto roles = SongText::authorRoles();
    REQUIRE(roles.size() == static_cast<qsizetype>(std::size(seventhslide::model::k_author_role_types)));
    for (qsizetype i = 0; i < roles.size(); ++i) {
        const auto role = roles.at(i).toMap();
        CHECK(role.value(QStringLiteral("key")).toString().toStdString()
              == seventhslide::model::k_author_role_types[static_cast<std::size_t>(i)]);
        CHECK_FALSE(role.value(QStringLiteral("label")).toString().isEmpty());
    }
    CHECK(roles.at(0).toMap().value(QStringLiteral("label")) == QStringLiteral("Words"));
}
