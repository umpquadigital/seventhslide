.pragma library

// The keys that go to a section of a song, and the verse code each asks for: a
// letter alone is any section of its type. The web remote has the same ones
// (src/remote/web/js/verse-keys.js).

const sections = {
    "Alt+A": "v1", "Alt+S": "v2", "Alt+D": "v3", "Alt+F": "v4", "Alt+G": "v5", "Alt+H": "v6",
    "Alt+C": "c1", "Alt+X": "c2", "Alt+Z": "c3",
    "Alt+B": "b1", "Alt+N": "b2", "Alt+M": "b3",
    "Alt+P": "p", "Alt+I": "i", "Alt+O": "e", "Alt+T": "o"
}

const keys = Object.keys(sections)

/// The key that goes to section ``code`` ("v1"); empty when none does.
function keyOf(code) {
    return keys.find(key => sections[key] === code || sections[key] === code.charAt(0)) ?? ""
}
