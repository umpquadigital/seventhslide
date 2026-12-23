#include "seventhslide/render/css_color.hpp"

#include <seventhslide/util/strings.hpp>

#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace seventhslide::render {
namespace {

/// A CSS number, or a percentage of ``full``.
[[nodiscard]] std::optional<double> parse_number(std::string_view token, double full)
{
    token = util::trim_view(token);
    if (token.empty()) {
        return std::nullopt;
    }
    const bool percent = token.back() == '%';
    if (percent) {
        token.remove_suffix(1);
        token = util::trim_view(token);
    }
    bool ok = false;
    const double v = QString::fromUtf8(token).toDouble(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return percent ? v * full / 100.0 : v;
}

/// A component of ``rgb()`` or its alpha onto 0-255: ``0`` to ``full``, or
/// ``0-100%`` of it.
[[nodiscard]] std::optional<int> parse_component(std::string_view token, double full)
{
    const auto v = parse_number(token, full);
    if (!v) {
        return std::nullopt;
    }
    return std::clamp(static_cast<int>(std::lround(*v * (255.0 / full))), 0, 255);
}

/// ``rgb(...)`` / ``rgba(...)``. Accepts comma or whitespace separators and the
/// modern ``r g b / a`` slash form.
[[nodiscard]] QColor parse_functional(std::string_view s)
{
    const bool rgba = util::starts_with_ci(s, "rgba(");
    const bool rgb = !rgba && util::starts_with_ci(s, "rgb(");
    if (!rgba && !rgb) {
        return {};
    }
    const auto open = s.find('(');
    if (s.back() != ')') {
        return {};
    }
    std::string_view body = s.substr(open + 1, s.size() - open - 2);

    std::string_view alpha_token;
    if (const auto slash = body.find('/'); slash != std::string_view::npos) {
        alpha_token = body.substr(slash + 1);
        body = body.substr(0, slash);
    }

    // Split on commas, falling back to whitespace for the modern syntax.
    std::vector<std::string_view> parts;
    const bool comma = body.find(',') != std::string_view::npos;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= body.size(); ++i) {
        const bool sep = i == body.size()
            || (comma ? body[i] == ',' : (body[i] == ' ' || body[i] == '\t'));
        if (!sep) {
            continue;
        }
        const auto token = util::trim_view(body.substr(start, i - start));
        if (!token.empty()) {
            parts.push_back(token);
        }
        start = i + 1;
    }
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
