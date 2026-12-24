import QtQuick
import QtWebChannel
import QtWebEngine

// A web page's view, made by webengine_renderer.cpp. Muted: the page's sound
// reaches the mixer through web_page_sound.hpp's script instead, so it is
// heard only through its stack's fader. No scroll bars on an output; media
// starts without a click, as a countdown page expects.
WebEngineView {
    id: view
    property real pageZoom: 1.0
    signal problem(string text)
    signal loaded()
    signal navigated()

    onUrlChanged: view.navigated()
    onCanGoBackChanged: view.navigated()
    // A link to a new window (target=_blank, window.open) opens here: an
    // off-screen page has no other window to open it in. Loaded as a link
    // is, so Previous comes back from it.
    onNewWindowRequested: function (request) { view.url = request.requestedUrl }

    webChannel: WebChannel { id: channel }
    /// Hear the page through ``listener``: ``code`` runs in every frame of
    /// it, before the page's own scripts.
    function listen(code, listener) {
        channel.registerObjects({ seventhslideSound: listener })
        const script = WebEngine.script()
        script.name = "seventhslide-sound"
        script.sourceCode = code
        script.injectionPoint = WebEngineScript.DocumentCreation
        script.worldId = WebEngineScript.MainWorld
        script.runsOnSubFrames = true
        userScripts.insert(script)
    }

    audioMuted: true
    backgroundColor: "black"
    settings.showScrollBars: false
    settings.playbackRequiresUserGesture: false
    onPageZoomChanged: view.zoomFactor = view.pageZoom

    // Chromium's own pop-ups (its menu, alert and confirm boxes, file and
    // colour pickers, sign-in boxes, tooltips) would be drawn into the page,
    // and so onto the outputs: each is turned down. Leaving the page is let
    // through, or a page that asks first could not be reloaded.
    onContextMenuRequested: function (request) { request.accepted = true }
    onJavaScriptDialogRequested: function (request) {
        request.accepted = true
        if (request.type === JavaScriptDialogRequest.DialogTypeBeforeUnload)
            request.dialogAccept()
        else
            request.dialogReject()
    }
    onFileDialogRequested: function (request) {
        request.accepted = true
        request.dialogReject()
    }
    onColorDialogRequested: function (request) {
        request.accepted = true
        request.dialogReject()
    }
    onAuthenticationDialogRequested: function (request) {
        request.accepted = true
        request.dialogReject()
    }
    onTooltipRequested: function (request) { request.accepted = true }
    onLoadingChanged: function (info) {
        if (info.status === WebEngineView.LoadSucceededStatus) {
            // Chromium keeps a zoom per site; this page's is its own.
            view.zoomFactor = view.pageZoom
            view.problem("")
            view.loaded()
        } else if (info.status === WebEngineView.LoadFailedStatus) {
            view.problem(info.errorString)
        }
    }
}
