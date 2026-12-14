import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: pane

    signal actionRequested(string action)
    signal hideRequested()

    readonly property bool canManage: backend.opened && !backend.environmentBusy && !backend.running
    readonly property alias menuVisible: manageMenu.visible

    color: theme.colors.surface
    border.color: theme.colors.border

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 15
        spacing: 10

        RowLayout {
            Layout.fillWidth: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Environment")
                font.pixelSize: Math.round(theme.textSize * 1.18)
                font.weight: Font.DemiBold
            }
            NotebookButton {
                objectName: "hideEnvironmentButton"
                text: "×"
                font.pixelSize: 18
                Accessible.name: qsTr("Hide Environment")
                ToolTip.visible: hovered
                ToolTip.text: Accessible.name
                onClicked: pane.hideRequested()
            }
        }

        Label {
            Layout.fillWidth: true
            text: backend.managedEnvironment ? qsTr("Notebook-managed uv environment") : qsTr("Existing uv project")
            wrapMode: Text.Wrap
            font.weight: Font.DemiBold
        }
        Label {
            Layout.fillWidth: true
            text: backend.environmentPath
            textFormat: Text.PlainText
            visible: text.length > 0
            wrapMode: Text.WrapAnywhere
            maximumLineCount: 3
            elide: Text.ElideRight
            color: theme.colors.muted
            font.family: "monospace"
            horizontalAlignment: Text.AlignLeft
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 7

            Rectangle {
                implicitWidth: 7
                implicitHeight: 7
                radius: 4
                color: backend.environmentBusy || backend.running ? theme.colors.amber
                       : backend.kernelActive ? theme.colors.green : theme.colors.muted
            }
            Label {
                Layout.fillWidth: true
                text: backend.environmentBusy ? qsTr("Working on the environment…")
                                              : backend.running ? qsTr("Kernel busy")
                                                                : backend.kernelActive ? qsTr("Kernel ready") : qsTr("Kernel stopped")
                wrapMode: Text.Wrap
                color: theme.colors.muted
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            NotebookButton {
                objectName: "prepareEnvironmentButton"
                Layout.fillWidth: true
                visible: !backend.environmentBusy
                enabled: pane.canManage
                emphasis: NotebookButton.Primary
                text: qsTr("Prepare")
                onClicked: pane.actionRequested("prepare")
            }
            NotebookButton {
                id: manageButton
                Layout.fillWidth: true
                visible: !backend.environmentBusy
                enabled: pane.canManage
                emphasis: NotebookButton.Secondary
                text: qsTr("Manage ▾")
                onClicked: manageMenu.open()

                Menu {
                    id: manageMenu
                    y: manageButton.height + 4
                    Material.background: theme.colors.toolbar
                    Material.roundedScale: theme.radius

                    MenuItem {
                        objectName: "syncEnvironmentButton"
                        text: qsTr("Sync")
                        onTriggered: pane.actionRequested("sync")
                    }
                    MenuSeparator { }
                    MenuItem {
                        objectName: "addDependencyButton"
                        text: qsTr("Add Dependency…")
                        onTriggered: pane.actionRequested("add")
                    }
                    MenuItem {
                        objectName: "removeDependencyButton"
                        text: qsTr("Remove Dependency…")
                        onTriggered: pane.actionRequested("remove")
                    }
                    MenuItem {
                        objectName: "selectPythonButton"
                        text: qsTr("Python Version…")
                        onTriggered: pane.actionRequested("python")
                    }
                }
            }
            NotebookButton {
                objectName: "cancelEnvironmentButton"
                Layout.fillWidth: true
                text: qsTr("Cancel Environment Task")
                visible: backend.environmentBusy
                emphasis: NotebookButton.Secondary
                onClicked: backend.cancelEnvironment()
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 6
            text: qsTr("Activity Log")
            font.weight: Font.DemiBold
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: theme.radius
            color: theme.colors.output

            ScrollView {
                objectName: "environmentLogView"
                anchors.fill: parent
                clip: true
                contentWidth: availableWidth
                visible: backend.environmentLog.length > 0

                TextArea {
                    text: backend.environmentLog
                    textFormat: TextEdit.PlainText
                    horizontalAlignment: TextEdit.AlignLeft
                    wrapMode: TextEdit.WrapAnywhere
                    readOnly: true
                    selectByMouse: true
                    padding: 9
                    font.family: "monospace"
                    color: theme.foreground
                    selectionColor: theme.colors.selection
                    selectedTextColor: theme.foreground
                    Accessible.name: qsTr("Activity Log")
                    background: null
                }
            }

            Label {
                anchors.fill: parent
                visible: backend.environmentLog.length === 0
                text: qsTr("No environment activity yet.")
                wrapMode: Text.Wrap
                color: theme.colors.muted
                padding: 9
            }
        }
    }
}
