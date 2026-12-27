#!/usr/bin/env python3
"""Check that the web remote's look comes from Style.qml.

The remote (src/remote/web) cannot read Style.qml, so css/tokens.css copies
the tokens it uses: one custom property per Style token, the name in kebab
case (``--panel-row-hover`` for ``panelRowHover``), the same value. This
fails when

  - a token names nothing in Style.qml, or has another value there;
  - any other stylesheet of the remote writes a colour itself (#hex, rgb(),
    hsl()), rather than through a token;
  - the page's theme colour (index.html, manifest.webmanifest) is not
    Style's pageBg.

Tokens the remote needs that the app has no use for (a touch target, the
phone's safe areas) are ``--remote-...`` and may not be colours.
"""
import json
import re
import sys

from _check import ROOT, blank, report, source_files

STYLE = ROOT / "src" / "ui" / "Style.qml"
WEB = "src/remote/web"
TOKENS = f"{WEB}/css/tokens.css"

# Read with comments blanked, strings kept: a colour is a string.
PROPERTY_RE = re.compile(
    r'^\s*readonly property (color|int|real) (\w+):\s*(.+?)\s*$', re.M)
TOKEN_RE = re.compile(r'^\s*--([\w-]+)\s*:\s*([^;]+);', re.M)
COLOUR_LITERAL_RE = re.compile(r'#[0-9a-fA-F]{3,8}\b|\b(?:rgba?|hsla?)\s*\(')


def number(expr: str) -> float:
    """A Style number: a literal, or a fraction such as ``71 / 255``."""
    if not re.fullmatch(r'[\d.\s/*+-]+', expr):
        raise ValueError(expr)
    return float(eval(expr, {"__builtins__": {}}))  # digits and operators only


def colour(text: str, alpha_first: bool = False):
    """(r, g, b, a) of a colour as Style.qml or CSS writes it, a in 0..1;
    None for something that is not a colour. Of eight hex digits the first
    two are the alpha in QML (``alpha_first``), the last two in CSS."""
    text = text.strip().strip('"')
    if re.fullmatch(r'#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})', text):
        digits = text[1:] if len(text) > 4 else "".join(c * 2 for c in text[1:])
        parts = [int(digits[i:i + 2], 16) for i in range(0, len(digits), 2)]
        a = parts.pop(0 if alpha_first else 3) / 255 if len(parts) == 4 else 1.0
        return (*parts, a)
    m = re.fullmatch(r'(Qt\.rgba|rgba?)\((.*)\)', text)
    if not m or m.group(2).count(',') not in (2, 3):
        return None
    parts = [number(p.strip()) for p in m.group(2).split(',')]
    scale = 255 if m.group(1) == 'Qt.rgba' else 1
    return (*(round(p * scale) for p in parts[:3]), parts[3] if len(parts) == 4 else 1.0)


def style_token(raw: dict, name: str):
    """The kind and value of Style.qml's ``name``, an alias followed; the value
    is None when it is computed. ``raw`` is each property's kind and text."""
    kind, value = raw[name]
    alias = value.removeprefix("style.")
    if alias in raw:
        return style_token(raw, alias)
    if kind == "color":
        return "color", colour(value, alpha_first=True)
    try:
        return "number", number(value)
    except ValueError:
        return kind, None


def camel(kebab: str) -> str:
    head, *rest = kebab.split('-')
    return head + ''.join(word[:1].upper() + word[1:] for word in rest)


def same_colour(a, b) -> bool:
    return a is not None and b is not None and a[:3] == b[:3] and abs(a[3] - b[3]) < 0.006


def check() -> list[str]:
    problems: list[str] = []
    style = {name: (kind, value) for kind, name, value
             in PROPERTY_RE.findall(blank(STYLE.read_text(encoding="utf-8"), strings=False))}
    sheets = dict(source_files([WEB], {".css"}))
    if TOKENS not in sheets:
        return [f"{TOKENS} is missing"]

    for name, value in TOKEN_RE.findall(blank(sheets.pop(TOKENS), strings=False)):
        value = value.strip()
        where = f"tokens.css --{name}"
        if name.startswith('remote-'):
            if COLOUR_LITERAL_RE.search(value):
                problems.append(f"{where}: the remote's own tokens may not be colours")
            continue
        key = camel(name)
        if key not in style:
            problems.append(f"{where}: Style.qml has no {key}")
            continue
        kind, want = style_token(style, key)
        if kind == "color":
            got = colour(value)
            if got is None:
                problems.append(f"{where}: {value!r} is not a colour; Style's {key} is one")
            elif not same_colour(got, want):
                problems.append(f"{where}: {value} is not Style's {key} {want}")
        elif kind == "number":
            m = re.fullmatch(r'(-?[\d.]+)(px)?', value)
            if not m or abs(float(m.group(1)) - want) > 1e-6:
                problems.append(f"{where}: {value} is not Style's {key} ({want:g})")
        else:
            problems.append(f"{where}: Style's {key} is computed, so it cannot be copied")

    for sheet, text in sheets.items():
        for n, line in enumerate(blank(text, strings=False).split("\n"), 1):
            if COLOUR_LITERAL_RE.search(line):
                problems.append(f"{sheet}:{n}: a colour written out; use a token from tokens.css")

    page_bg = style_token(style, "pageBg")[1]
    theme = re.search(r'<meta name="theme-color" content="([^"]+)"',
                      (ROOT / WEB / "index.html").read_text(encoding="utf-8"))
    if not theme or not same_colour(colour(theme.group(1)), page_bg):
        problems.append("index.html: theme-color is not Style's pageBg")
    manifest = json.loads((ROOT / WEB / "manifest.webmanifest").read_text(encoding="utf-8"))
    for key in ("theme_color", "background_color"):
        if not same_colour(colour(manifest.get(key, "")), page_bg):
            problems.append(f"manifest.webmanifest: {key} is not Style's pageBg")
    return problems


def main() -> int:
    return report("remote tokens", check())


if __name__ == "__main__":
    sys.exit(main())
