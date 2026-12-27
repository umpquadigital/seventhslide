import QtQuick
import SeventhSlide

// Something the app reports about a row (AUTO, CUED, VIEW ONLY); words people
// type are TagChips. ``tone``: "grey" (the default), "blue" (in use), "accent"
// (solid blue: a default theme), "ghost" (over a picture: one it could be),
// "danger" (a stack blanked) or "freeze" (a stack frozen).
Rectangle {
    id: badge
    property string text: ""
    property string tone: "grey"
    /// Shown in capitals. Off for a name with its own casing (NIrV).
    property bool capitals: true

    implicitWidth: label.implicitWidth + 10
    implicitHeight: label.implicitHeight + 6
    radius: 2
    color: badge.tone === "blue" ? Style.badgeBlueBg
         : badge.tone === "accent" ? Style.accent
         : badge.tone === "danger" ? Style.btnDangerHover
         : badge.tone === "freeze" ? Style.btnFreezeOnBot
         : badge.tone === "ghost" ? Style.badgeGhostBg
         : Style.badgeBg
    border.width: badge.tone === "ghost" ? 1 : 0
    border.color: Style.badgeGhostEdge

    Text {
        id: label
        anchors.centerIn: parent
        text: badge.capitals ? badge.text.toUpperCase() : badge.text
        color: badge.tone === "blue" ? Style.badgeBlueInk
             : badge.tone === "accent" || badge.tone === "freeze" ? Style.textOnAccent
             : badge.tone === "danger" ? Style.btnDangerInkHover
             : badge.tone === "ghost" ? Style.badgeGhostInk
             : Style.badgeInk
        font.pixelSize: Style.fontCaption
        font.bold: true
        font.letterSpacing: 0.4
    }
}
