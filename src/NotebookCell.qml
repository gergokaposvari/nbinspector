import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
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
    readonly property bool inViewport: visible && !!view
                                       && y + height > view.contentY && y < view.contentY + view.height
    readonly property bool isCode: cellKind === "code"
    readonly property Menu loadedMenu: cellMenuLoader.item as Menu
    readonly property bool menuVisible: loadedMenu !== null && loadedMenu.visible

    signal selectionRequested()
    signal editingRequested()
    signal runRequested()

    width: view ? view.width : 0
    height: cellBody.implicitHeight + 22

    Rectangle {
        id: card
        width: Math.max(0, Math.min(960, cell.width - 40))
        height: cell.height
        anchors.horizontalCenter: parent.horizontalCenter
        color: theme.colors.surface
        border.color: cell.selected ? theme.accent : theme.colors.border
        radius: theme.radius

        HoverHandler { id: cellHover }
    }

    ColumnLayout {
        id: cellBody
        width: Math.max(0, card.width - 24)
        anchors.horizontalCenter: card.horizontalCenter
        y: 11
        spacing: 7

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            spacing: 5

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitWidth: cellLabels.implicitWidth

                RowLayout {
                    id: cellLabels
                    anchors.fill: parent
                    spacing: 9

                    Label {
                        text: qsTr("Cell %L1").arg(cell.index + 1)
                        textFormat: Text.PlainText
                        color: cell.selected ? theme.accent : theme.foreground
                        font.weight: Font.DemiBold
                    }

                    Label {
                        text: cell.kindLabel
                        textFormat: Text.PlainText
                        color: cell.isCode ? theme.colors.cyan
                                           : cell.cellKind === "markdown" ? theme.colors.amber : theme.colors.muted
                        elide: Text.ElideRight
                    }

                    Label {
                        visible: cell.isCode
                        text: cell.cellCount < 0 ? "[ ]" : qsTr("[%L1]").arg(cell.cellCount)
                        color: theme.colors.muted
                        font.family: "monospace"
                    }

                    Item { Layout.fillWidth: true }
                }

                TapHandler {
                    onTapped: cell.selectionRequested()
                    onDoubleTapped: if (!cell.editing) cell.editingRequested()
                }
            }

            RowLayout {
                visible: cell.selected || cellHover.hovered
                spacing: 2

                NotebookButton {
                    objectName: "inlineRunButton"
                    visible: cell.isCode && !cell.selected
                    enabled: !backend.running && !backend.environmentBusy
                    text: qsTr("Run")
                    focusPolicy: Qt.TabFocus
                    onClicked: cell.runRequested()
                }

                NotebookButton {
                    objectName: "editCellButton"
                    text: cell.editing ? qsTr("Show Preview") : qsTr("Edit Cell")
                    focusPolicy: Qt.TabFocus
                    onClicked: cell.editingRequested()
                }

                NotebookButton {
                    id: cellMenuButton
                    objectName: "cellMenuButton"
                    text: "⋯"
                    font.pixelSize: 18
                    focusPolicy: Qt.TabFocus
                    Accessible.name: qsTr("Cell Actions")
                    ToolTip.visible: hovered && !cell.menuVisible
                    ToolTip.text: Accessible.name
                    onClicked: {
                        cell.selectionRequested()
                        cellMenuLoader.active = true
                        if (cell.loadedMenu)
                            cell.loadedMenu.open()
                    }

                    Loader {
                        id: cellMenuLoader
                        active: false
                        sourceComponent: Menu {
                            objectName: "cellMenu"
                            parent: cellMenuButton
                            y: cellMenuButton.height + 4
                            Material.background: theme.colors.toolbar
                            Material.roundedScale: theme.radius

                            MenuItem {
                                text: qsTr("Move Up")
                                enabled: cell.index > 0
                                onTriggered: backend.moveCell(cell.cellKey, -1)
                            }
                            MenuItem {
                                text: qsTr("Move Down")
                                enabled: cell.index + 1 < backend.cellTotal
                                onTriggered: backend.moveCell(cell.cellKey, 1)
                            }
                            MenuSeparator { }
                            MenuItem {
                                text: qsTr("Change to Python")
                                enabled: !cell.isCode && !backend.running
                                onTriggered: backend.setKind(cell.cellKey, "code")
                            }
                            MenuItem {
                                text: qsTr("Change to Markdown")
                                enabled: cell.cellKind !== "markdown" && !backend.running
                                onTriggered: backend.setKind(cell.cellKey, "markdown")
                            }
                            MenuItem {
                                text: qsTr("Change to Raw")
                                enabled: cell.cellKind !== "raw" && !backend.running
                                onTriggered: backend.setKind(cell.cellKey, "raw")
                            }
                            MenuSeparator { }
                            MenuItem {
                                objectName: "clearOutputsAction"
                                text: qsTr("Clear Outputs")
                                enabled: cell.cellHasOutputs && !backend.running
                                onTriggered: backend.clearOutputs(cell.cellKey)
                            }
                            MenuItem {
                                objectName: "deleteCellAction"
                                text: qsTr("Delete Cell")
                                enabled: !backend.running
                                onTriggered: backend.deleteCell(cell.cellKey)
                            }
                        }
                    }
                }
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

            TapHandler {
                onTapped: cell.selectionRequested()
                onDoubleTapped: cell.editingRequested()
            }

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
                        padding: 4
                        text: backend.markdownPreview(cell.cellSource)
                        textFormat: Text.RichText
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }

            Component {
                id: plainSource
                Rectangle {
                    implicitHeight: Math.min(178, codePreview.implicitHeight)
                    color: theme.colors.editor
                    radius: theme.radius
                    clip: true

                    TextEdit {
                        id: codePreview
                        objectName: cell.isCode ? "pythonPreview" : ""
                        readonly property string source: cell.cellSource.length > 6000
                                                         ? cell.cellSource.slice(0, 6000) + "\n…" : cell.cellSource
                        readonly property var highlightColors: cell.isCode && source.length && cell.inViewport ? theme.colors : null
                        property bool documentReady: false

                        width: parent.width
                        padding: 10
                        text: source || qsTr("Empty cell")
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.WrapAnywhere
                        horizontalAlignment: TextEdit.AlignLeft
                        readOnly: true
                        activeFocusOnTab: false
                        font.family: "monospace"
                        font.pixelSize: theme.textSize
                        color: source ? theme.foreground : theme.colors.muted

                        onHighlightColorsChanged: {
                            if (documentReady)
                                backend.highlightPython(textDocument, highlightColors !== null, highlightColors || theme.colors)
                        }
                        Component.onCompleted: {
                            documentReady = true
                            if (highlightColors)
                                backend.highlightPython(textDocument, true, highlightColors)
                        }
                    }
                }
            }
        }

        Item {
            id: outputFrame
            Layout.fillWidth: true
            Layout.preferredHeight: cell.outputHeight
            visible: cell.cellHasOutputs

            TapHandler { onTapped: cell.selectionRequested() }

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
                    implicitHeight: Math.max(24, Math.min(285, outputBody.implicitHeight + topPadding + bottomPadding))
                    onImplicitHeightChanged: cell.outputHeight = implicitHeight
                    clip: true
                    padding: 7
                    contentWidth: availableWidth
                    contentHeight: outputBody.implicitHeight
                    background: Rectangle {
                        color: theme.colors.output
                        radius: theme.radius
                    }

                    Column {
                        id: outputBody
                        width: outputView.availableWidth
                        spacing: 6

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
                                        font.pixelSize: theme.textSize
                                        horizontalAlignment: TextEdit.AlignLeft
                                        wrapMode: TextEdit.WrapAnywhere
                                        readOnly: true
                                        selectByMouse: true
                                        activeFocusOnTab: false
                                        padding: 3
                                        color: result.modelData.kind === "error" ? theme.colors.red : theme.foreground
                                        selectionColor: theme.colors.selection
                                        selectedTextColor: theme.foreground
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
