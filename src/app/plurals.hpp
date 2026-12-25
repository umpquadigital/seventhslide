#pragma once

// The English forms of every string that counts with %n ("%n file(s)" reads
// "1 file" and "3 files"): src/i18n/seventhslide_en.ts, which the build turns
// into a .qm file inside the program.

namespace seventhslide::app {

/// Installs the forms on the application object, just after it is made; they
/// go with it. Whether they were found and installed: without them, which is
/// logged, counts read "(s)".
bool install_english_plurals();

} // namespace seventhslide::app
