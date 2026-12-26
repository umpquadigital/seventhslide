// Starts the application before each test case, and deletes the objects the
// test case queued with deleteLater when it ends.
//
// One application serves every test case and goes only after the last
// (test_main.cpp). A test case ctest runs alone has it too, before its first
// line, so a test or a fixture need not ask for it (ensure_qt_application is
// for the programs without this listener).
//
// A delete still queued at the end of a test case would otherwise run during a
// later one. Delivering it here means it runs at the same point whether ctest
// runs the test case alone or the whole suite runs in one process, and any
// problem it causes shows up in the test case that queued it.

#include "test_qt_app.hpp"

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

namespace {

class QtForEachTest : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testCaseStarting(const Catch::TestCaseInfo& /*test*/) override
    {
        seventhslide::test::ensure_qt_application();
    }

    void testCaseEnded(const Catch::TestCaseStats& /*stats*/) override
    {
        seventhslide::test::flush_deferred_deletes();
    }
};

}  // namespace

CATCH_REGISTER_LISTENER(QtForEachTest)
