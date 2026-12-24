#include "song_text.hpp"

#include "qvariant_json.hpp"

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/author.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/util/strings.hpp>

#include <QSet>
#include <QVariantMap>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::app {
namespace {

std::string lower_utf8(const QString& s)
{
    return s.toLower().toStdString();
}

[[nodiscard]] std::vector<std::string> verse_labels(const QVariantList& verses)
{
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(verses.size()));
    for (const auto& v : verses) {
        out.push_back(v.toMap().value(QStringLiteral("label")).toString().toStdString());
    }
    return out;
}

/// The verse of ``verses`` that is ``type`` ``number``, ``except`` skipped;
/// -1 for none.
[[nodiscard]] int find_verse(const QVariantList& verses, const QString& type, int number, int except)
{
    return parse::find_verse_label(verse_labels(verses), type.toStdString(), number, except);
}

}  // namespace

QStringList SongText::verseTypes()
{
    QStringList out;
    for (const auto& type : parse::k_verse_types) {
        if (type.code != 't') {
            out.push_back(QString::fromUtf8(type.name));
        }
    }
    return out;
}

QString SongText::defaultArrangementName()
{
    return QString::fromUtf8(theme::k_default_arrangement_name);
}

QString SongText::inheritAboveId()
{
    return QString::fromUtf8(theme::k_inherit_above);
}

int SongText::maxVerseNumber()
{
    return parse::k_max_verse_number;
}

QVariantList SongText::authorRoles()
{
    QVariantList out;
    for (const auto role : model::k_author_role_types) {
        QString label;
        if (role == model::k_author_role_words) {
            label = tr("Words");
        } else if (role == model::k_author_role_music) {
            label = tr("Music");
        } else if (role == model::k_author_role_translation) {
            label = tr("Translation");
        } else if (role == model::k_author_role_arrangement) {
            label = tr("Arrangement");
        } else {
            label = tr("Other");
        }
        out.push_back(QVariantMap{{QStringLiteral("key"), QString::fromUtf8(role)},
                                  {QStringLiteral("label"), label}});
    }
    return out;
}

QVariantList SongText::verses(const QString& lyrics)
{
    QVariantList out;
    for (const auto& v : parse::labelled_verses(lyrics.toStdString())) {
        out.push_back(QVariantMap{{QStringLiteral("label"), QString::fromUtf8(v.label)},
                                  {QStringLiteral("content"), QString::fromUtf8(v.content)}});
    }
    return out;
}

QString SongText::lyrics(const QVariantList& verses)
{
    std::vector<parse::LabelledVerse> list;
    list.reserve(static_cast<std::size_t>(verses.size()));
    for (const auto& v : verses) {
        const auto m = v.toMap();
        list.push_back(parse::LabelledVerse{m.value(QStringLiteral("label")).toString().toStdString(),
                                            m.value(QStringLiteral("content")).toString().toStdString()});
    }
    return QString::fromUtf8(parse::join_labelled_verses(list));
}

QString SongText::labelToCode(const QString& label)
{
    return QString::fromUtf8(parse::label_to_code(label.toStdString()));
}

QString SongText::baseVerseCode(const QString& code)
{
    const auto lower = lower_utf8(code);
    const auto base = parse::base_verse_code(lower);
    return base == lower ? code : QString::fromUtf8(base);
}

bool SongText::isTitleCode(const QString& code)
{
    return parse::is_title_code(lower_utf8(code));
}

bool SongText::isThemeCode(const QString& code)
{
    return parse::is_theme_code(lower_utf8(code));
}

QString SongText::verseDisplayName(const QString& label)
{
    return QString::fromStdString(parse::verse_display_name(label.toStdString()));
}

int SongText::verseTypeIndex(const QString& label)
{
    return static_cast<int>(verseTypes().indexOf(verseTypeName(label)));
}

QString SongText::verseTypeName(const QString& label)
{
    return QString::fromUtf8(parse::editor_verse_type(label.toStdString()));
}

int SongText::verseNumber(const QString& label)
{
    return parse::verse_number(label.toStdString());
}

QString SongText::makeVerseLabel(const QString& type, int number)
{
    return QString::fromStdString(parse::make_verse_label(type.toStdString(), number));
}

int SongText::nextFreeVerseNumber(const QVariantList& verses,
                                  const QString& type,
                                  int preferred,
                                  int except)
{
    return parse::next_free_verse_number(verse_labels(verses), type.toStdString(), preferred,
                                         except);
}

QString SongText::verseNumbersTaken(const QString& type)
{
    return tr("Every %1 number up to %2 is taken.").arg(type).arg(parse::k_max_verse_number);
}

QVariantMap SongText::renumberVerse(const QVariantList& verses,
                                    const QStringList& order,
                                    int index,
                                    const QString& type,
                                    int number)
{
    const QVariantMap unchanged{{QStringLiteral("changed"), false}};
    if (index < 0 || index >= verses.size()) {
        return unchanged;
    }
    const auto label_at = [&](qsizetype i) {
        return verses.at(i).toMap().value(QStringLiteral("label")).toString();
    };
    const auto code_of = [](const QString& label) {
        return baseVerseCode(labelToCode(label)).toUpper();
    };
    const QString new_type = verseTypeName(type);
    int n = std::clamp(number, 1, parse::k_max_verse_number);
    const QString old_label = label_at(index);
    const QString old_type = verseTypeName(old_label);
    const int old_number = verseNumber(old_label);
    const QString old_code = code_of(old_label);
    const int other = find_verse(verses, new_type, n, index);
    const bool swap = other >= 0 && old_type.compare(new_type, Qt::CaseInsensitive) == 0;
    if (other >= 0 && !swap) {
        n = nextFreeVerseNumber(verses, new_type, n, index);
        if (n < 0) {
            return {{QStringLiteral("changed"), false},
                    {QStringLiteral("error"), verseNumbersTaken(new_type)}};
        }
    }
    const QString new_label = makeVerseLabel(new_type, n);
    if (!swap && new_label.compare(old_label, Qt::CaseInsensitive) == 0) {
        return unchanged;
    }
    QVariantList next = verses;
    const auto relabel = [&](qsizetype i, const QString& label) {
        QVariantMap verse = next.at(i).toMap();
        verse.insert(QStringLiteral("label"), label);
        next[i] = verse;
    };
    relabel(index, new_label);
    if (swap) {
        relabel(other, makeVerseLabel(old_type, old_number));
    }
    // The order's codes follow: the verse's old code becomes its new one,
    // and with a swap the other way round too.
    const QString new_code = code_of(new_label);
    QStringList next_order = order;
    if (!old_code.isEmpty() && old_code != new_code) {
        for (auto& code : next_order) {
            const QString upper = code.toUpper();
            if (upper == old_code) {
                code = new_code;
            } else if (swap && upper == new_code) {
                code = old_code;
            }
        }
    }
    return {{QStringLiteral("changed"), true},
            {QStringLiteral("verses"), next},
            {QStringLiteral("order"), next_order},
            {QStringLiteral("orderChanged"), next_order != order},
            {QStringLiteral("swapped"), swap ? other : -1}};
}

QStringList SongText::orderTokens(const QString& order)
{
    QStringList out;
    for (const auto& token : parse::verse_order_tokens(order.toStdString())) {
        out.push_back(QString::fromStdString(token));
    }
    return out;
}

QString SongText::next_theme_code(const QStringList& chips)
{
    std::set<int> taken;
    for (const auto& chip : chips) {
        const auto code = lower_utf8(chip);
        if (parse::is_theme_code(code)) {
            if (const auto n = util::parse_leading_int(std::string_view(code).substr(2))) {
                taken.insert(*n);
            }
        }
    }
    int n = 1;
    while (taken.contains(n)) {
        ++n;
    }
    return QStringLiteral("TH%1").arg(n);
}

bool SongText::firstLineHasChord(const QString& lyrics)
{
    const auto text = lyrics.toStdString();
    std::string first = text.substr(0, text.find('\n'));
    for (auto at = first.find(model::k_forced_split); at != std::string::npos;
         at = first.find(model::k_forced_split, at)) {
        first.erase(at, model::k_forced_split.size());
    }
    return layout::has_chords(first);
}

QString SongText::chordLabel(const QString& chord)
{
    return QString::fromStdString(music::chord_label(chord.toStdString()));
}

QStringList SongText::withTopic(const QStringList& topics, const QString& topic)
{
    std::vector<std::string> list;
    list.reserve(static_cast<std::size_t>(topics.size()) + 1);
    for (const auto& t : topics) {
        list.push_back(t.toStdString());
    }
    list.push_back(topic.toStdString());
    QStringList out;
    for (const auto& t : model::normalize_song_topics(list)) {
        out.push_back(QString::fromStdString(t));
    }
    return out;
}

QVariantMap SongText::unpackThemeMap(const QVariantMap& themeMap, const QString& order)
{
    const QVariantList stored = themeMap.value(QStringLiteral("arrangements")).toList();
    if (stored.isEmpty()) {
        const QString first = nextArrangementId({});
        return {{QStringLiteral("arrangements"),
                 QVariantList{QVariantMap{{QStringLiteral("id"), first},
                                          {QStringLiteral("name"), defaultArrangementName()},
                                          {QStringLiteral("order"), order},
                                          {QStringLiteral("chips"), QVariantMap{}}}}},
                {QStringLiteral("active"), first}};
    }
    QVariantList arrangements;
    for (const auto& value : stored) {
        const QVariantMap a = value.toMap();
        const QString name = a.value(QStringLiteral("name")).toString();
        arrangements.push_back(QVariantMap{
            {QStringLiteral("id"), a.value(QStringLiteral("id")).toString()},
            {QStringLiteral("name"), name.isEmpty() ? defaultArrangementName() : name},
            {QStringLiteral("order"),
             QString::fromStdString(parse::number_titles(
                 a.value(QStringLiteral("order")).toString().toStdString()))},
            {QStringLiteral("chips"), chipMaps(a.value(QStringLiteral("chips")).toMap())}});
    }
    return {{QStringLiteral("arrangements"), arrangements},
            {QStringLiteral("active"), themeMap.value(QStringLiteral("active")).toString()}};
}

QVariantMap SongText::chipMaps(const QVariantMap& maps)
{
    QVariantMap out;
    for (auto it = maps.cbegin(); it != maps.cend(); ++it) {
        const auto id = theme::canonical_theme_chip_id(it.key().toStdString());
        if (!id.empty()) {
            out.insert(QString::fromStdString(id), it.value().toMap());
        }
    }
    return out;
}

QString SongText::nextArrangementId(const QVariantList& arrangements)
{
    QSet<QString> taken;
    for (const auto& a : arrangements) {
        taken.insert(a.toMap().value(QStringLiteral("id")).toString());
    }
    int n = 1;
    while (taken.contains(QStringLiteral("a%1").arg(n))) {
        ++n;
    }
    return QStringLiteral("a%1").arg(n);
}

QVariantMap SongText::packThemeMap(const QVariantList& arrangements, const QString& active)
{
    return to_qvariant(
               theme::pack_song_theme_map(to_json(arrangements), active.toStdString()).to_json())
        .toMap();
}

QVariantMap SongText::previousThemeMap(const QVariantMap& chips,
                                       const QStringList& order,
                                       int place)
{
    if (place < 0 || place >= order.size()) {
        return {};
    }
    const auto picks = theme::previous_chip_picks(theme::chip_maps_from_json(to_json(chips)),
                                                  order.join(QLatin1Char(' ')).toStdString(),
                                                  static_cast<std::size_t>(place));
    return to_qvariant(picks.to_json()).toMap();
}

}  // namespace seventhslide::app
