import QtQuick
import SeventhSlide

// The Settings dialog's Remote & API tab: whether the API is on, and the web
// remote with it, its PIN and port, which are saved with the dialog's Save,
// so they are only loaded and read back here; and the API's tokens, which are
// made and revoked at once (RemoteController).
QtObject {
    id: state

    property bool remoteOn: false
    /// The web remote's own switch: kept as it is while the API is off, when
    /// the page shows it off.
    property bool webRemoteOn: true
    property string remotePin: ""
    required property SessionFacade session
    property int remotePort: state.session.defaultRemotePort
    property RemoteController remote: null
    readonly property bool remoteAvailable: state.remote !== null

    /// The addresses a phone can open (one per network this computer is on),
    /// and the one the page shows, copies and draws as a QR code: while the
    /// web remote is served, as saved.
    readonly property var addresses: state.remoteAvailable && state.remote.running
                                     && state.session.webRemoteEnabled ? state.remote.joinUrls : []
    property int addressIndex: 0
    readonly property string address: state.addresses.length
                                      ? state.addresses[Math.min(state.addressIndex,
                                                                 state.addresses.length - 1)]
                                      : ""

    /// The tokens, as the controller lists them, and why none can be made or
    /// revoked now ("" when they can).
    readonly property var tokens: state.remoteAvailable ? state.remote.tokens : []
    readonly property string tokensHeld: state.remoteAvailable ? state.remote.tokensHeld : ""
    /// The token picked in the table (its ``id``), which Revoke acts on.
    property string selectedTokenId: ""
    readonly property var selectedToken: state.tokens.find(t => t.id === state.selectedTokenId) || null
    readonly property bool canRevokeSelected: !!state.selectedToken && !state.tokensHeld.length

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    /// New token was pressed.
    signal newTokenAsked()
    /// Confirm before revoking the picked token.
    signal revokeAsked(string message)

    /// Take the stored values from app settings ``d``.
    function load(d) {
        state.remoteOn = !!d.remoteEnabled
        state.webRemoteOn = !!d.webRemoteEnabled
        state.remotePin = d.remotePin || ""
        state.remotePort = d.remotePort
    }

    /// The page opens fresh: no token picked.
    function reset() {
        state.selectedTokenId = ""
    }

    /// Make a token named ``name``, which may also run the show (``control``),
    /// change services (``rundown``), change songs (``library``) and turn
    /// outputs on and off (``setup``): ``{secret}`` or ``{error}``.
    function makeToken(name, control, rundown, library, setup) {
        const scopes = []
        if (control)
            scopes.push("control")
        if (rundown)
            scopes.push("rundown")
        if (library)
            scopes.push("library")
        if (setup)
            scopes.push("setup")
        return state.remote.makeToken(name, scopes)
    }
    function revokeSelected() {
        if (state.canRevokeSelected)
            state.revokeAsked(qsTr("Revoke “%1”? The program that uses it can no longer use the API, "
                                   + "and its connections close.").arg(state.selectedToken.name))
    }
    /// The confirm was accepted.
    function performRevoke() {
        const err = state.remote.revokeToken(state.selectedTokenId)
        if (!err.length)
            state.selectedTokenId = ""
        state.reported(err)
    }
}
