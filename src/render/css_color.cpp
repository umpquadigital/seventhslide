#include "seventhslide/render/css_color.hpp"

#include <seventhslide/util/strings.hpp>

#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace seventhslide::render {
namespace {

/// A component of ``rgb()`` or its alpha onto 0-255: ``0`` to ``full``, or
/// ``0-100%`` of it.
[[nodiscard]] std::optional<int> parse_component(std::string_view token, double full)
{
    token = util::trim_view(token);
    const bool percent = token.ends_with('%');
    if (percent) {
        token.remove_suffix(1);
        token = util::trim_view(token);
    }
    bool ok = false;
    double v = QString::fromUtf8(token).toDouble(&ok);
    if (!ok) {
        return std::nullopt;
    }
    if (percent) {
        v = v * full / 100.0;
    }
    return std::clamp(static_cast<int>(std::lround(v * (255.0 / full))), 0, 255);
}

/// ``rgb(...)`` / ``rgba(...)``. Accepts comma or whitespace separators and the
/// modern ``r g b / a`` slash form.
[[nodiscard]] QColor parse_functional(std::string_view s)
{
    if (s.back() != ')'
        || (!util::starts_with_ci(s, "rgb(") && !util::starts_with_ci(s, "rgba("))) {
        return {};
    }
    const auto open = s.find('(');
    std::string_view body = s.substr(open + 1, s.size() - open - 2);

    std::string_view alpha_token;
    if (const auto slash = body.find('/'); slash != std::string_view::npos) {
        alpha_token = body.substr(slash + 1);
        body = body.substr(0, slash);
        if (alpha_token.empty()) {
            return {};
        }
    }

    auto parts = body.find(',') != std::string_view::npos ? util::split(body, ",")
                                                          : util::split_ws(body);
    std::erase_if(parts, [](std::string_view part) { return util::trim_view(part).empty(); });
    if (parts.size() == 4 && alpha_token.empty()) {
        alpha_token = parts[3];
    }
    if (parts.size() < 3) {
        return {};
    }

    const auto r = parse_component(parts[0], 255.0);
    const auto g = parse_component(parts[1], 255.0);
    const auto b = parse_component(parts[2], 255.0);
    const auto a = alpha_token.empty() ? std::optional(255) : parse_component(alpha_token, 1.0);
    return r && g && b && a ? QColor(*r, *g, *b, *a) : QColor();
}

} // namespace

QColor css_color(std::string_view css)
{
    const std::string_view s = util::trim_view(css);
    if (s.empty() || s == "none") {
        return {};
    }
    if (const QColor fn = parse_functional(s); fn.isValid()) {
        return fn;
    }
    return QColor(QString::fromUtf8(s));
}

QColor css_color_or(std::string_view css, const QColor& fallback)
{
    const QColor c = css_color(css);
    return c.isValid() ? c : fallback;
}

std::string css_color_hex(std::string_view css)
{
    const QColor c = css_color(css);
    if (!c.isValid()) {
        return {};
    }
    const QString hex = c.alpha() == 255 ? c.name(QColor::HexRgb) : c.name(QColor::HexArgb);
    return hex.toStdString();
}

} // namespace seventhslide::render
