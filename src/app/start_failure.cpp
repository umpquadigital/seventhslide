#include "start_failure.hpp"

#include <QString>

#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace seventhslide::app {

void show_start_failure(const QStringList& errors)
{
#if defined(_WIN32)
    // The first few: the rest follow from them, and a box has no scrollbar.
    constexpr qsizetype k_shown = 8;
    QString text = QStringLiteral("SeventhSlide could not open its window.");
    if (!errors.isEmpty()) {
        text += QStringLiteral("\n\n") + errors.mid(0, k_shown).join(QLatin1Char('\n'));
        if (errors.size() > k_shown) {
            text += QStringLiteral("\n(and %1 more)").arg(errors.size() - k_shown);
        }
    }
    const std::wstring wide = text.toStdWString();
    MessageBoxW(nullptr, wide.c_str(), L"SeventhSlide", MB_OK | MB_ICONERROR);
#else
    Q_UNUSED(errors);
#endif
}

}  // namespace seventhslide::app
