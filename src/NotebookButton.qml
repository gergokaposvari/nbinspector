import QtQuick
import QtQuick.Controls

Button {
    id: control

    enum Emphasis { Quiet, Secondary, Primary }
    property int emphasis: NotebookButton.Quiet
    readonly property bool primary: emphasis === NotebookButton.Primary

    hoverEnabled: true
    leftInset: 0
    rightInset: 0
    topInset: 0
    bottomInset: 0
    leftPadding: emphasis === NotebookButton.Quiet ? 9 : 13
    rightPadding: leftPadding
    topPadding: 5
    bottomPadding: 5
    implicitWidth: Math.max(32, contentItem.implicitWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(32, contentItem.implicitHeight + topPadding + bottomPadding)
    font.weight: primary ? Font.DemiBold : Font.Medium

    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: !control.enabled ? theme.colors.muted
               : control.primary ? theme.accentForeground : theme.foreground
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: theme.radius
        color: {
            if (control.primary) {
                if (!control.enabled)
                    return theme.colors.accentSoft
                if (control.down)
                    return Qt.darker(theme.accent, 1.15)
                return control.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent
            }
            if (control.checked || (control.enabled && (control.down || control.hovered)))
                return theme.colors.accentSoft
            return control.emphasis === NotebookButton.Secondary ? theme.colors.toolbar : "transparent"
        }
        border.width: control.visualFocus || control.emphasis === NotebookButton.Secondary ? 1 : 0
        border.color: control.visualFocus ? (control.primary ? theme.accentForeground : theme.accent) : theme.colors.border
    }
}
