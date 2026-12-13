#include "plurals.hpp"

#include <QCoreApplication>
#include <QString>
#include <QtLogging>

namespace seventhslide::app {

EnglishPlurals::EnglishPlurals()
{
    if (!translator_.load(QStringLiteral(":/i18n/seventhslide_en.qm"))) {
        qWarning("The English plural forms are not in the program: counts read \"(s)\"");
        return;
    }
    installed_ = QCoreApplication::installTranslator(&translator_);
}

EnglishPlurals::~EnglishPlurals()
{
    if (installed_) {
        (void)QCoreApplication::removeTranslator(&translator_);
    }
}

} // namespace seventhslide::app
