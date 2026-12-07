import QtQuick
import SeventhSlide

// ``text`` as a QR code, drawn at a whole number of pixels per module, which
// keeps it sharp: as large as ``maxSide`` allows, and at least two pixels a
// module. Nothing for empty text.
Image {
    id: qr

    property string text: ""
    /// The most it may measure across.
    property int maxSide: 112

    readonly property int modules: qr.text.length ? QrCode.extent(qr.text) : 1
    /// What it measures across, for its layout to size it by.
    readonly property int side: qr.modules * Math.max(2, Math.floor(qr.maxSide / Math.max(1, qr.modules)))

    source: qr.text.length ? QrCode.url(qr.text) : ""
    sourceSize: Qt.size(qr.side, qr.side)
    smooth: false
}
