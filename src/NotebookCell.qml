import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: cell
    objectName: "notebookCell"

    required property int index
    required property string cellKey
    required property string cellKind
    required property string cellSource
    required property int cellCount
    required property int cellRevision
    required property bool cellHasOutputs

    property bool selected: false
    property bool editing: false
    property string kindLabel: ""
    property real outputHeight: 72
    readonly property alias editorSlot: editorHost
    readonly property ListView view: ListView.view

    signal selectionRequested()
    signal editingRequested()
    signal runRequested()

    width: view ? view.width : 0
    height: cellBody.implicitHeight + 20
    color: theme.colors.lighter_background || Qt.tint(theme.background, Qt.alpha(theme.foreground, 0.035))
    border.color: selected ? theme.accent : Qt.alpha(theme.foreground, 0.16)
    radius: theme.radius

    TapHandler {
        onTapped: cell.selectionRequested()
        onDoubleTapped: cell.editingRequested()
    }

    ColumnLayout {
        id: cellBody
        width: parent.width - 24
        x: 12
        y: 10
        spacing: 5

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Label {
                text: qsTr("Cell %L1").arg(cell.index + 1)
                color: cell.selected ? theme.accent : theme.foreground
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                text: cell.kindLabel
                opacity: 0.8
                elide: Text.ElideRight
            }
            Label {
                visible: cell.cellKind === "code"
                text: cell.cellCount < 0 ? "[ ]" : qsTr("[%L1]").arg(cell.cellCount)
                opacity: 0.8
                font.family: "monospace"
                LayoutMirroring.enabled: false
            }
            ToolButton {
                objectName: "inlineRunButton"
                visible: cell.cellKind === "code"
                enabled: !backend.running && !backend.environmentBusy
                text: qsTr("Run")
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: cell.runRequested()
            }
        }

        Item {
            id: editorHost
            Layout.fillWidth: true
            Layout.preferredHeight: 244
            visible: cell.editing
        }

        Loader {
            Layout.fillWidth: true
            active: !cell.editing
            visible: active
            sourceComponent: cell.cellKind === "markdown" && cell.cellSource.length > 0 ? markdownSource : plainSource

            Component {
                id: markdownSource
                ScrollView {
                    id: markdownView
                    implicitHeight: Math.min(270, markdownLabel.implicitHeight)
                    contentWidth: availableWidth
                    contentHeight: markdownLabel.implicitHeight
                    clip: true

                    Label {
                        id: markdownLabel
                        width: markdownView.availableWidth
                        text: backend.markdownPreview(cell.cellSource)
                        textFormat: Text.RichText
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }
            Component {
                id: plainSource
                Item {
                    implicitHeight: Math.min(178, sourceLabel.implicitHeight)
                    clip: true

                    Label {
                        id: sourceLabel
                        readonly property string source: cell.cellSource.length > 6000
                                                         ? cell.cellSource.slice(0, 6000) + "\n…" : cell.cellSource
                        width: parent.width
                        bottomPadding: 8
                        text: source || qsTr("Empty cell")
                        textFormat: Text.PlainText
                        wrapMode: Text.WrapAnywhere
                        horizontalAlignment: Text.AlignLeft
                        LayoutMirroring.enabled: false
                        font.family: "monospace"
                        opacity: source ? 1 : 0.65
                    }
                }
            }
        }

        Item {
            id: outputFrame
            Layout.fillWidth: true
            Layout.preferredHeight: cell.outputHeight
            visible: cell.cellHasOutputs

            Loader {
                id: outputLoader
                anchors.fill: parent
                // Reserve the last measured height for this delegate, but release its
                // preview strings, rich documents and images when its output scrolls away.
                readonly property real outputTop: cell.y + cellBody.y + outputFrame.y
                active: outputFrame.visible && !!cell.view
                        && outputTop + outputFrame.height > cell.view.contentY
                        && outputTop < cell.view.contentY + cell.view.height
                sourceComponent: ScrollView {
                    id: outputView
                    objectName: "cellOutputView"
                    readonly property var previews: {
                        // The model's revision invalidates this lookup without exposing
                        // output payloads as roles on every model row.
                        void cell.cellRevision
                        return backend.outputPreview(cell.cellKey)
                    }
                    implicitHeight: Math.max(24, Math.min(285, outputBody.implicitHeight + 10))
                    onImplicitHeightChanged: cell.outputHeight = implicitHeight
                    clip: true
                    padding: 5
                    contentWidth: availableWidth
                    contentHeight: outputBody.implicitHeight
                    background: Rectangle {
                        color: theme.background
                        radius: Math.min(theme.radius, 4)
                    }

                    Column {
                        id: outputBody
                        width: outputView.availableWidth
                        spacing: 6
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true

                        Repeater {
                            model: outputView.previews

                            Loader {
                                id: result
                                required property var modelData
                                width: outputBody.width
                                sourceComponent: modelData.kind === "image" ? imageResult
                                                 : modelData.kind === "table" ? tableResult : textResult

                                Component {
                                    id: imageResult
                                    Image {
                                        objectName: "imageOutput"
                                        width: result.width
                                        height: status === Image.Ready && implicitWidth > 0
                                                ? Math.min(250, implicitHeight, width * implicitHeight / implicitWidth) : 58
                                        source: result.modelData.url
                                        sourceSize.width: 1400
                                        sourceSize.height: 900
                                        fillMode: Image.PreserveAspectFit
                                        horizontalAlignment: Image.AlignLeft
                                        asynchronous: true
                                        cache: false
                                        Accessible.name: qsTr("Image Output")

                                        Label {
                                            anchors.fill: parent
                                            visible: parent.status === Image.Error
                                            text: qsTr("Could not display this image.")
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                }
                                Component {
                                    id: tableResult
                                    Label {
                                        text: result.modelData.text
                                        textFormat: Text.RichText
                                        wrapMode: Text.WrapAnywhere
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                }
                                Component {
                                    id: textResult
                                    TextEdit {
                                        text: result.modelData.text || (result.modelData.kind === "unsupported"
                                                                       ? qsTr("Unsupported output") : "")
                                        textFormat: TextEdit.PlainText
                                        font.family: "monospace"
                                        horizontalAlignment: TextEdit.AlignLeft
                                        wrapMode: TextEdit.WrapAnywhere
                                        readOnly: true
                                        selectByMouse: true
                                        activeFocusOnTab: false
                                        padding: 3
                                        color: result.modelData.kind === "error" ? theme.colors.red || theme.foreground : theme.foreground
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: Qt.alpha(theme.foreground, 0.18)
            }
        }
    }
}
