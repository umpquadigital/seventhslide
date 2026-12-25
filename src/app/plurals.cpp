#include "plurals.hpp"

#include <QCoreApplication>
#include <QString>
#include <QTranslator>
#include <QtLogging>

namespace seventhslide::app {

bool install_english_plurals()
{
    auto* translator = new QTranslator(QCoreApplication::instance());
    if (!translator->load(QStringLiteral(":/i18n/seventhslide_en.qm"))) {
        qWarning("The English plural forms are not in the program: counts read \"(s)\"");
        return false;
    }
    return QCoreApplication::installTranslator(translator);
}

} // namespace seventhslide::app
