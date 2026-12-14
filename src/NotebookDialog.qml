import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Dialog {
    id: dialog
    property bool rightToLeft: false

    anchors.centerIn: Overlay.overlay
    width: Math.min(480, parent ? parent.width - 32 : 480)
    padding: 18
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Material.roundedScale: theme.radius

    background: Rectangle {
        color: theme.background
        border.color: Qt.alpha(theme.foreground, 0.24)
        radius: theme.radius
    }

    header: Label {
        text: dialog.title
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.bold: true
        padding: 18
        bottomPadding: 4
        LayoutMirroring.enabled: dialog.rightToLeft
    }
}
