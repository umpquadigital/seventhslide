import QtWebEngine

// Where pages keep what they store (sign-ins, cookies, local storage) and
// their cache; webengine_renderer.cpp gives both folders.
WebEngineProfile {
    storageName: "pages"
    offTheRecord: false
}
