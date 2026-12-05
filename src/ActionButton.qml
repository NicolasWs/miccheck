import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A plain filled button: the accent for the action that fixes the main
// problem, a quiet gray for everything else.
Button {
    id: button
    property bool primary: false

    implicitHeight: 36
    leftPadding: 16
    rightPadding: 16
    font.bold: primary

    contentItem: Label {
        text: button.text
        font: button.font
        color: button.primary ? theme.accentForeground : "white"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }

    background: Rectangle {
        radius: Math.min(6, theme.radius)
        color: button.primary ? theme.accent : "#2a2a30"
        opacity: button.down ? 0.75 : button.hovered ? 0.9 : 1
        border.width: button.visualFocus ? 2 : 0
        border.color: "white"
    }
}
