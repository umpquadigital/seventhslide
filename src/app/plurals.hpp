#pragma once

// The English forms of every string that counts with %n ("%n file(s)" reads
// "1 file" and "3 files"): src/i18n/seventhslide_en.ts, which the build turns
// into a .qm file inside the program (docs/CODING.md, "Wording"). Held for as
// long as the application object, from just after it is made.

#include <QTranslator>

namespace seventhslide::app {

class EnglishPlurals {
public:
    /// Installs the forms on the application object, which must exist.
    EnglishPlurals();
    ~EnglishPlurals();
    EnglishPlurals(const EnglishPlurals&) = delete;
    EnglishPlurals& operator=(const EnglishPlurals&) = delete;
    EnglishPlurals(EnglishPlurals&&) = delete;
    EnglishPlurals& operator=(EnglishPlurals&&) = delete;

    /// Whether the forms were found and installed.
    [[nodiscard]] bool installed() const { return installed_; }

private:
    QTranslator translator_;
    bool installed_ = false;
};

} // namespace seventhslide::app
