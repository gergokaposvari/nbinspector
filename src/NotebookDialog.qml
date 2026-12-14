import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Dialog {
    id: dialog

    anchors.centerIn: Overlay.overlay
    width: Math.min(500, parent ? parent.width - 32 : 500)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Material.roundedScale: theme.radius

    Overlay.modal: Rectangle { color: "#990b0d17" }

    background: Rectangle {
        color: theme.colors.surface
        border.color: theme.colors.border
        radius: theme.radius
    }

    header: Label {
        text: dialog.title
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: theme.foreground
        font.pixelSize: Math.round(theme.textSize * 1.3)
        font.weight: Font.DemiBold
        padding: 20
        bottomPadding: 0
    }
}
