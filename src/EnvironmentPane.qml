import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: pane

    signal actionRequested(string action)
    signal hideRequested()

    color: theme.colors.lighter_background || Qt.tint(theme.background, Qt.alpha(theme.foreground, 0.045))
    border.color: Qt.alpha(theme.foreground, 0.14)
    radius: theme.radius

    component EnvironmentButton: Button {
        Layout.fillWidth: true
        Layout.preferredHeight: 36
        Material.roundedScale: theme.radius
        enabled: backend.opened && !backend.environmentBusy && !backend.running
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 5

        RowLayout {
            Layout.fillWidth: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Environment")
                font.bold: true
            }
            ToolButton {
                objectName: "hideEnvironmentButton"
                Layout.preferredHeight: 32
                text: "×"
                Accessible.name: qsTr("Hide Environment")
                Material.roundedScale: theme.radius
                onClicked: pane.hideRequested()
            }
        }

        Label {
            Layout.fillWidth: true
            text: backend.managedEnvironment ? qsTr("Notebook-managed uv environment") : qsTr("Existing uv project")
            wrapMode: Text.Wrap
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            text: backend.environmentPath
            textFormat: Text.PlainText
            visible: text.length > 0
            wrapMode: Text.WrapAnywhere
            font.family: "monospace"
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
        }
        Label {
            Layout.fillWidth: true
            text: backend.environmentBusy ? qsTr("Working on the environment…")
                                          : backend.running ? qsTr("Kernel busy")
                                                            : backend.kernelActive ? qsTr("Kernel ready") : qsTr("Kernel stopped")
            wrapMode: Text.Wrap
            opacity: 0.78
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            EnvironmentButton {
                objectName: "prepareEnvironmentButton"
                text: qsTr("Prepare")
                onClicked: pane.actionRequested("prepare")
            }
            EnvironmentButton {
                objectName: "syncEnvironmentButton"
                text: qsTr("Sync")
                onClicked: pane.actionRequested("sync")
            }
        }
        EnvironmentButton {
            objectName: "addDependencyButton"
            text: qsTr("Add Dependency…")
            onClicked: pane.actionRequested("add")
        }
        EnvironmentButton {
            objectName: "removeDependencyButton"
            text: qsTr("Remove Dependency…")
            onClicked: pane.actionRequested("remove")
        }
        EnvironmentButton {
            objectName: "selectPythonButton"
            text: qsTr("Python Version…")
            onClicked: pane.actionRequested("python")
        }
        EnvironmentButton {
            objectName: "cancelEnvironmentButton"
            text: qsTr("Cancel Environment Task")
            visible: backend.environmentBusy
            enabled: backend.environmentBusy
            onClicked: backend.cancelEnvironment()
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 8
            text: qsTr("Activity Log")
            font.bold: true
        }

        ScrollView {
            objectName: "environmentLogView"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            visible: backend.environmentLog.length > 0

            TextArea {
                text: backend.environmentLog
                textFormat: TextEdit.PlainText
                horizontalAlignment: TextEdit.AlignLeft
                LayoutMirroring.enabled: false
                wrapMode: TextEdit.WrapAnywhere
                readOnly: true
                selectByMouse: true
                font.family: "monospace"
                Accessible.name: qsTr("Activity Log")
                Material.roundedScale: theme.radius
                background: null
            }
        }
        Label {
            Layout.fillWidth: true
            visible: backend.environmentLog.length === 0
            text: qsTr("No environment activity yet.")
            wrapMode: Text.Wrap
            opacity: 0.72
        }
        Item {
            visible: backend.environmentLog.length === 0
            Layout.fillHeight: true
        }
    }
}
