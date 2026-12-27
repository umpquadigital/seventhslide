#include "shutdown_watchdog.hpp"

#include <catch2/catch_session.hpp>

#ifdef SEVENTHSLIDE_HAS_WEBENGINE
#include "webengine_renderer.hpp"
#endif

#include <QCoreApplication>
#include <QLocale>

int main(int argc, char* argv[])
{
#ifdef SEVENTHSLIDE_HAS_WEBENGINE
    // Qt WebEngine sets up before the application, as in the app's main().
    if (qEnvironmentVariableIsSet("SEVENTHSLIDE_TEST_WEBENGINE")) {
        seventhslide::app::initialize_web_engine();
    }
#endif
    // Dates, times and the order of names follow the locale. A test of another
    // locale sets it, and puts this one back.
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    const int result = Catch::Session().run(argc, argv);
    seventhslide::test::arm_shutdown_watchdog(argc, argv, result);
    // Left to the end of the process, the application would outlive the
    // QThreadStorage slots Qt destroys with the other statics, and Qt would
    // warn once per slot.
    delete QCoreApplication::instance();
    seventhslide::test::enter_shutdown_step(seventhslide::test::ShutdownStep::Exiting);
    seventhslide::test::end_before_dll_teardown(result);
    return result;
}
