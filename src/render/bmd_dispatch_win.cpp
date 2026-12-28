// What the SDK's DeckLinkAPIDispatch.cpp is elsewhere. On Windows Desktop
// Video registers its objects with the system, and COM makes them.

// First: the SDK's class and interface ids are defined here, not only declared.
#include <initguid.h>

#include "bmd_internal.hpp"

namespace {

/// The window's thread has COM from Qt. This gives it to every thread that
/// never asked for it (an output's writer), for as long as the program runs.
void start_com()
{
    static CO_MTA_USAGE_COOKIE cookie = nullptr;
    [[maybe_unused]] static const HRESULT started = CoIncrementMTAUsage(&cookie);
}

/// A new object of the driver's class ``cls``; null without the driver.
template <typename T>
T* create(REFCLSID cls)
{
    start_com();
    T* made = nullptr;
    CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&made));
    return made;
}

}  // namespace

IDeckLinkIterator* CreateDeckLinkIteratorInstance()
{
    return create<IDeckLinkIterator>(CLSID_CDeckLinkIterator);
}

IDeckLinkAPIInformation* CreateDeckLinkAPIInformationInstance()
{
    return create<IDeckLinkAPIInformation>(CLSID_CDeckLinkAPIInformation);
}
