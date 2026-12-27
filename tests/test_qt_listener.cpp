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
        // Left queued, they would run during a later test case, and a problem
        // they cause would show there.
        seventhslide::test::flush_deferred_deletes();
    }
};

}  // namespace

CATCH_REGISTER_LISTENER(QtForEachTest)
