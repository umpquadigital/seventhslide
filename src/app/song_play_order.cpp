#include "song_play_order.hpp"

#include "song_text.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::app {
namespace {

/// Where item ``index`` is once item ``from`` has moved to ``to``: the moved
/// one follows the move, the ones between shift by one.
[[nodiscard]] int index_after_move(int index, int from, int to)
{
    if (index == from) {
        return to;
    }
    if (from < index && index <= to) {
        return index - 1;
    }
    if (to <= index && index < from) {
        return index + 1;
    }
    return index;
}

}  // namespace

void SongPlayOrder::setChips(const QStringList& chips)
{
    set_chips(chips);
}

void SongPlayOrder::set_chips(QStringList chips)
{
    if (chips == chips_) {
        return;
    }
    chips_ = std::move(chips);
    emit chipsChanged();
    emit themeChipsChanged();
    emit pickedVerseChanged();
    emit themePlaceChanged();
    emit showingThemesChanged();
}

void SongPlayOrder::setPicked(int picked)
{
    if (picked == picked_) {
        return;
    }
    picked_ = picked;
    emit pickedChanged();
    emit pickedVerseChanged();
}

QString SongPlayOrder::pickedVerse() const
{
    const auto code = chips_.value(picked_).toUpper();
    return SongText::isTitleCode(code) || SongText::isThemeCode(code) ? QString() : code;
}

void SongPlayOrder::setMaps(const QVariantMap& maps)
{
    if (maps == maps_) {
        return;
    }
    maps_ = maps;
    emit mapsChanged();
}

int SongPlayOrder::themePlace() const
{
    if (theme_code_.isEmpty()) {
        return -1;
    }
    if (theme_index_ >= 0 && theme_index_ < chips_.size() && is_open_theme(chips_.at(theme_index_))) {
        return theme_index_;
    }
    for (int i = 0; i < chips_.size(); ++i) {
        if (is_open_theme(chips_.at(i))) {
            return i;
        }
    }
    return -1;
}

void SongPlayOrder::setThemeOpen(bool open)
{
    if (open == theme_open_) {
        return;
    }
    theme_open_ = open;
    emit themeOpenChanged();
    emit showingThemesChanged();
}

bool SongPlayOrder::showingThemes() const
{
    return theme_open_ && !theme_codes().isEmpty();
}

QVariantList SongPlayOrder::themeChips() const
{
    QVariantList out;
    for (int i = 0; i < chips_.size(); ++i) {
        if (SongText::isThemeCode(chips_.at(i))) {
            out.push_back(QVariantMap{{QStringLiteral("code"), chips_.at(i).toUpper()},
                                      {QStringLiteral("orderIndex"), i}});
        }
    }
    return out;
}

void SongPlayOrder::append(const QString& code)
{
    set_chips(chips_ + QStringList{code});
    setPicked(static_cast<int>(chips_.size()) - 1);
    setThemeOpen(false);
}

QString SongPlayOrder::appendTheme()
{
    const auto code = SongText::next_theme_code(chips_);
    auto maps = maps_;
    maps.insert(code, QVariantMap{});
    setMaps(maps);
    append(code);
    pick_theme(code, static_cast<int>(chips_.size()) - 1);
    setThemeOpen(true);
    return code;
}

QString SongPlayOrder::pick(int index)
{
    if (index < 0 || index >= chips_.size()) {
        return {};
    }
    const auto code = chips_.at(index);
    setPicked(index);
    if (SongText::isThemeCode(code)) {
        pick_theme(code, index);
        setThemeOpen(true);
        return {};
    }
    setThemeOpen(false);
    return SongText::isTitleCode(code) ? QString() : code.toUpper();
}

void SongPlayOrder::pickVerse(const QString& code)
{
    const auto want = code.toUpper();
    int at = -1;
    for (int i = 0; i < chips_.size(); ++i) {
        if (chips_.at(i).toUpper() == want) {
            at = i;
            break;
        }
    }
    setPicked(at);
}

void SongPlayOrder::insert(const QString& code, int at)
{
    const auto count = static_cast<int>(chips_.size());
    const int pos = at < 0 || at > count ? count : at;
    auto next = chips_;
    next.insert(pos, code);
    set_chips(std::move(next));
    if (picked_ >= pos) {
        setPicked(picked_ + 1);
    }
    if (theme_index_ >= pos) {
        set_theme_index(theme_index_ + 1);
    }
}

void SongPlayOrder::remove(int index)
{
    if (index < 0 || index >= chips_.size()) {
        return;
    }
    const auto code = chips_.at(index).toUpper();
    auto next = chips_;
    next.removeAt(index);
    set_chips(std::move(next));
    if (picked_ == index) {
        setPicked(std::min(index, static_cast<int>(chips_.size()) - 1));
    } else if (picked_ > index) {
        setPicked(picked_ - 1);
    }
    if (theme_index_ > index) {
        set_theme_index(theme_index_ - 1);
    }
    if (SongText::isThemeCode(code)) {
        // Its map goes with its last place in the order: a change that still
        // plays elsewhere keeps it.
        const bool still_plays = std::any_of(chips_.cbegin(), chips_.cend(), [&](const QString& chip) {
            return chip.toUpper() == code;
        });
        if (!still_plays) {
            auto maps = maps_;
            maps.remove(code);
            setMaps(maps);
        }
        if (theme_code_ == code) {
            ensure_theme();
        }
    }
    follow_theme();
}

void SongPlayOrder::move(int from, int insertBefore)
{
    const auto count = static_cast<int>(chips_.size());
    if (from < 0 || from >= count || insertBefore < 0 || insertBefore > count) {
        return;
    }
    const int to = insertBefore > from ? insertBefore - 1 : insertBefore;
    if (to == from) {
        return;
    }
    auto next = chips_;
    next.move(from, to);
    set_chips(std::move(next));
    if (picked_ >= 0) {
        setPicked(index_after_move(picked_, from, to));
    }
    if (theme_index_ >= 0) {
        set_theme_index(index_after_move(theme_index_, from, to));
    }
}

void SongPlayOrder::pick_theme(const QString& code)
{
    const auto id = code.toUpper();
    theme_code_ = SongText::isThemeCode(id) ? id : QString();
    emit themeChanged();
    emit themePlaceChanged();
    emit themeLoaded();
}

void SongPlayOrder::pick_theme(const QString& code, int index)
{
    theme_index_ = index;
    pick_theme(code);
}

void SongPlayOrder::resetTheme()
{
    clear_theme();
    ensure_theme();
}

void SongPlayOrder::load(const QString& order, const QVariantMap& maps)
{
    set_chips(SongText::orderTokens(order.trimmed()));
    setMaps(SongText::chipMaps(maps));
    setPicked(chips_.isEmpty() ? -1 : 0);
    resetTheme();
    follow_theme();
}

void SongPlayOrder::keepThemeMap(const QVariantMap& map)
{
    setMaps(mapsWith(maps_, theme_code_, map));
}

QVariantMap SongPlayOrder::mapsWith(const QVariantMap& maps, const QString& code,
                                    const QVariantMap& map)
{
    const auto id = code.toUpper();
    if (!SongText::isThemeCode(id)) {
        return maps;
    }
    auto out = maps;
    out.insert(id, map);
    return out;
}

QVariantMap SongPlayOrder::themeMap() const
{
    return theme_code_.isEmpty() ? QVariantMap() : maps_.value(theme_code_).toMap();
}

void SongPlayOrder::set_theme_index(int index)
{
    if (index == theme_index_) {
        return;
    }
    theme_index_ = index;
    emit themePlaceChanged();
}

void SongPlayOrder::clear_theme()
{
    theme_code_.clear();
    theme_index_ = -1;
    emit themeChanged();
    emit themePlaceChanged();
    emit themeLoaded();
}

void SongPlayOrder::ensure_theme()
{
    const auto codes = theme_codes();
    if (codes.isEmpty()) {
        clear_theme();
        return;
    }
    pick_theme(codes.contains(theme_code_) ? theme_code_ : codes.first());
}

void SongPlayOrder::follow_theme()
{
    if (!theme_open_) {
        return;
    }
    const int place = themePlace();
    if (place >= 0) {
        setPicked(place);
    } else {
        setThemeOpen(false);
    }
}

QStringList SongPlayOrder::theme_codes() const
{
    QStringList out;
    for (const auto& chip : chips_) {
        if (SongText::isThemeCode(chip)) {
            out.push_back(chip.toUpper());
        }
    }
    return out;
}

bool SongPlayOrder::is_open_theme(const QString& code) const
{
    return code.toUpper() == theme_code_;
}

}  // namespace seventhslide::app
