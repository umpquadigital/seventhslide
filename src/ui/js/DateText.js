.pragma library

// Dates and times as people type them: a date in day, month and year fields
// in the locale's order (DateParts), and a time as the locale writes one or
// as people type one. Kept as text: ``yyyy-MM-dd`` for a date, ``HH:mm`` for
// a time.

/// Locale.ShortFormat, which a library script cannot name.
const k_short_format = 1

/// The order of the day, month and year in date format ``format``
/// ("M/d/yy" is "MDY"); "MDY" when it has not all three.
function orderOf(format) {
    const f = String(format || "")
    const at = { M: f.indexOf("M"), D: f.indexOf("d"), Y: f.indexOf("y") }
    if (at.M < 0 || at.D < 0 || at.Y < 0)
        return "MDY"
    return ["M", "D", "Y"].sort(function (a, b) { return at[a] - at[b] }).join("")
}

/// What goes between the parts of date format ``format``: "/" in
/// "M/d/yy", "." in "dd.MM.yy" and "d. M. yyyy"; "/" when it is a space
/// or a word. Spaces and the marks that set a script's direction (Arabic's
/// "d\u200f/M\u200f/y") around it are not it.
function separatorOf(format) {
    const m = /[dMy]+[\s\u200e\u200f\u061c]*([^dMy\s'\u200e\u200f\u061c])/.exec(String(format || ""))
    return m ? m[1] : "/"
}

/// Date field ``part`` ("D", "M" or "Y") as it reads once typed: a day or
/// month as two digits ("4" is "04"), a two-digit year as this century's
/// ("26" is "2026"). Anything else as it is.
function tidyPart(part, text) {
    const t = String(text || "").trim()
    if (part === "Y")
        return /^\d{2}$/.test(t) ? "20" + t : t
    return /^[1-9]$/.test(t) ? "0" + t : t
}

/// The date ``day``, ``month``, ``year`` make, as ``yyyy-MM-dd``. A
/// two-digit year is this century's. "" when all three are empty; null
/// when one is, when the year is not two or four digits (or is before
/// 1000), or when they make no day (February 30, month 13).
function dateOf(day, month, year) {
    const d = String(day || "").trim()
    const m = String(month || "").trim()
    const y = tidyPart("Y", year)
    if (!d.length && !m.length && !y.length)
        return ""
    if (!/^\d{1,2}$/.test(d) || !/^\d{1,2}$/.test(m) || !/^\d{4}$/.test(y))
        return null
    const yn = Number(y)
    const mn = Number(m)
    const dn = Number(d)
    const at = new Date(yn, mn - 1, dn)
    if (yn < 1000 || at.getFullYear() !== yn || at.getMonth() !== mn - 1 || at.getDate() !== dn)
        return null
    return yn + "-" + pad(mn) + "-" + pad(dn)
}

/// ``date`` (``yyyy-MM-dd``) as its day, month and year: {D, M, Y}, each ""
/// for none.
function partsOf(date) {
    const day = /^(\d{4})-(\d{2})-(\d{2})$/.exec(String(date || ""))
    return { D: day ? day[3] : "", M: day ? day[2] : "", Y: day ? day[1] : "" }
}

/// ``day``, ``month``, ``year`` as typed, tidied, in ``order``, between
/// ``separator``s: what a refusal quotes.
function typedDate(day, month, year, order, separator) {
    const typed = { D: day, M: month, Y: year }
    return String(order).split("").map(function (c) {
        return tidyPart(c, typed[c])
    }).join(separator)
}

function pad(n) {
    return (n < 10 ? "0" : "") + n
}

/// ``HH:mm`` for hour ``h`` and minute ``min``.
function hhmm(h, min) {
    return pad(h) + ":" + pad(min)
}

/// ``text`` as ``HH:mm``: as ``locale`` writes a time ("오후 7:30",
/// "19 h 30"), or as people type one: "7:30", "19:30", "7:30 pm",
/// "730pm", "7pm", "19:30:00" (seconds dropped). "" for nothing typed;
/// null for what is not a time.
function parseTime(text, locale) {
    const typed = String(text || "").trim()
    if (!typed.length)
        return ""
    const local = Date.fromLocaleTimeString(locale, typed, k_short_format)
    if (!isNaN(local.getTime()))
        return hhmm(local.getHours(), local.getMinutes())
    const t = typed.toLowerCase().replace(/\s+|\./g, "")
    const m = /^(\d{1,2})(?::?(\d{2})(?::\d{2})?)?(am|pm|a|p)?$/.exec(t)
    if (!m)
        return null
    let h = Number(m[1])
    const min = m[2] ? Number(m[2]) : 0
    if (m[3]) {
        if (h < 1 || h > 12)
            return null
        if (m[3][0] === "p" && h < 12)
            h += 12
        if (m[3][0] === "a" && h === 12)
            h = 0
    }
    if (h > 23 || min > 59)
        return null
    return hhmm(h, min)
}

/// Time ``h``:``min`` as ``locale`` writes it, for a field's example.
function timeExample(h, min, locale) {
    return new Date(2000, 0, 1, h, min).toLocaleTimeString(locale, k_short_format)
}

/// ``HH:mm`` as ``locale`` writes it; "" for none.
function timeText(time, locale) {
    const m = /^(\d{2}):(\d{2})/.exec(String(time || ""))
    return m ? timeExample(Number(m[1]), Number(m[2]), locale) : ""
}
