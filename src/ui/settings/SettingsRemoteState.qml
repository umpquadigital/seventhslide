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
    /// Whether the web remote asks for a PIN, and the PIN typed: kept while
    /// this is off, so on again before Save it is still there.
    property bool pinOn: false
    property string remotePin: ""
    /// The PIN to save: "" is none.
    readonly property string pinToSave: state.pinOn ? state.remotePin : ""
    /// Why what is set cannot be saved, or "".
    readonly property string problem: state.pinOn && !state.remotePin.trim().length
                                      ? qsTr("The web remote's PIN needs six digits or more.") : ""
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
        state.pinOn = state.remotePin.length > 0
        state.remotePort = d.remotePort
    }

    /// The page opens fresh: no token picked.
    function reset() {
        state.selectedTokenId = ""
    }

    function revokeSelected() {
        if (state.canRevokeSelected)
            state.revokeAsked(qsTr("Revoke “%1”? The program that uses it can no longer use the API, "
                                   + "and its connections close.").arg(state.selectedToken.name))
    }
    /// The confirm was accepted.
    function performRevoke() {
        state.reported(state.remote.revokeToken(state.selectedTokenId))
    }
}
