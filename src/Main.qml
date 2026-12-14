import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "notebookWindow"
    width: 1160
    height: 760
    minimumWidth: 850
    minimumHeight: 610
    visible: true
    title: backend.opened ? qsTr("%1 — Notebook Inspector").arg(backend.title) + (backend.dirty ? " *" : "")
                          : qsTr("Notebook Inspector")
    color: theme.background
    font.pixelSize: theme.textSize

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: translator.rightToLeft
    readonly property color surface: theme.colors.lighter_background || Qt.tint(theme.background, Qt.alpha(theme.foreground, 0.045))
    readonly property color line: Qt.alpha(theme.foreground, 0.16)
    readonly property int selectedIndex: backend.selected
    readonly property bool kernelRunning: backend.running
    readonly property bool executable: backend.opened && !kernelRunning && !backend.environmentBusy
    readonly property bool modalQuestion: discardDialog.visible || trustDialog.visible || environmentDialog.visible || inputDialog.visible
    readonly property bool windowActions: !modalQuestion && !help.visible
    readonly property bool cellNavigation: windowActions && backend.opened && (outline.activeFocus || notebook.activeFocus)
    property bool environmentVisible: false
    property bool quitApproved: false

    // The delegate only supplies a place to draw. The document and its editing
    // mode belong to the window and follow the cell's stable key, not its row.
    property string editingKey: ""
    property bool populatingEditor: false
    property string editorModelSource: ""
    property string editorKind: ""
    readonly property NotebookCell currentCell: notebook.currentItem as NotebookCell
    readonly property NotebookCell editedCell: editingKey && currentCell && currentCell.cellKey === editingKey
                                               ? currentCell : null

    component ActionButton: Button {
        Material.roundedScale: theme.radius
    }
    component ActionMenuItem: MenuItem {
        Material.roundedScale: theme.radius
        LayoutMirroring.enabled: win.rightToLeft
    }

    function kindLabel(kind) {
        switch (kind) {
        case "code": return qsTr("Python")
        case "markdown": return qsTr("Markdown")
        default: return qsTr("Raw")
        }
    }

    function selectCell(index, focusNotebook) {
        if (index >= 0 && index < backend.cellTotal) {
            if (focusNotebook && (index !== selectedIndex || !editor.activeFocus))
                notebook.forceActiveFocus()
            backend.selected = index
        }
    }

    function revealSelection() {
        if (selectedIndex >= 0 && selectedIndex < notebook.count) {
            notebook.positionViewAtIndex(selectedIndex, ListView.Contain)
            outline.positionViewAtIndex(selectedIndex, ListView.Contain)
        }
    }

    function reconcileSelection() {
        if (editingKey && (!backend.opened || selectedIndex < 0
                || (currentCell && currentCell.index === selectedIndex && currentCell.cellKey !== editingKey)))
            endEditing(false)
    }

    function syncEditor(cell) {
        if (!cell || !editingKey || cell.cellKey !== editingKey || populatingEditor)
            return
        if (editorModelSource !== cell.cellSource) {
            const previousCursor = editor.cursorPosition
            populatingEditor = true
            editorModelSource = cell.cellSource
            editor.text = editorModelSource
            editor.cursorPosition = Math.min(previousCursor, editor.length)
            populatingEditor = false
        }
        if (editorKind !== cell.cellKind) {
            editorKind = cell.cellKind
            backend.highlightPython(editor.textDocument, editorKind === "code")
        }
    }

    function editSelectedCell() {
        const cell = currentCell
        if (!cell || cell.index !== selectedIndex)
            return
        if (editingKey !== cell.cellKey) {
            populatingEditor = true
            editingKey = cell.cellKey
            editorModelSource = cell.cellSource
            editor.text = editorModelSource
            editor.cursorPosition = 0
            populatingEditor = false
            syncEditor(cell)
        }
        editor.forceActiveFocus()
    }

    function endEditing(focusNotebook) {
        editingKey = ""
        editorModelSource = ""
        editorKind = ""
        populatingEditor = true
        backend.highlightPython(editor.textDocument, false)
        editor.clear()
        populatingEditor = false
        if (focusNotebook)
            notebook.forceActiveFocus()
    }

    function cellKey() {
        const cell = currentCell
        return cell && cell.index === selectedIndex ? cell.cellKey : ""
    }

    function runSelected(advance) {
        const key = cellKey()
        if (executable && key)
            backend.runCell(key, advance)
    }

    function changeCell(operation, value) {
        const key = cellKey()
        if (!key)
            return
        switch (operation) {
        case "move": backend.moveCell(key, value); break
        case "type": backend.setKind(key, value); break
        case "delete": backend.deleteCell(key); break
        case "clear": backend.clearOutputs(key); break
        }
    }

    function toggleHelp() {
        if (help.opened)
            help.close()
        else
            help.open()
    }

    onSelectedIndexChanged: {
        Qt.callLater(win.reconcileSelection)
        Qt.callLater(win.revealSelection)
    }
    onEditedCellChanged: syncEditor(editedCell)
    onKernelRunningChanged: if (!kernelRunning && inputDialog.pending) inputDialog.decide(false)
    onClosing: close => {
        if (!quitApproved) {
            close.accepted = false
            backend.requestQuit()
        }
    }

    Connections {
        target: backend
        function onDiscardRequested() { discardDialog.ask() }
        function onTrustRequested() { trustDialog.ask() }
        function onQuitApproved() { win.quitApproved = true; Qt.quit() }
        function onInputRequested(prompt, secret) { inputDialog.ask(prompt, secret) }
    }

    Shortcut { objectName: "openShortcut"; sequence: "Ctrl+O"; enabled: win.windowActions; onActivated: backend.requestOpen() }
    Shortcut { sequence: "Ctrl+E"; enabled: win.windowActions && backend.opened; onActivated: win.environmentVisible = !win.environmentVisible }
    Shortcut { objectName: "newShortcut"; sequence: "Ctrl+N"; enabled: win.windowActions; onActivated: backend.requestNew() }
    Shortcut { objectName: "saveShortcut"; sequence: "Ctrl+S"; enabled: win.windowActions && backend.opened; onActivated: backend.save() }
    Shortcut { objectName: "saveAsShortcut"; sequence: "Ctrl+Shift+S"; enabled: win.windowActions && backend.opened; onActivated: backend.saveAs() }
    Shortcut { objectName: "closeShortcut"; sequence: "Ctrl+W"; enabled: win.windowActions && backend.opened; onActivated: backend.requestClose() }
    Shortcut { objectName: "quitShortcut"; sequence: "Ctrl+Q"; enabled: win.windowActions; onActivated: backend.requestQuit() }
    Shortcut { objectName: "helpShortcut"; sequence: "F1"; enabled: !win.modalQuestion; onActivated: win.toggleHelp() }
    Shortcut { sequence: "Ctrl+?"; enabled: !win.modalQuestion; onActivated: win.toggleHelp() }
    Shortcut { objectName: "runShortcut"; sequence: "Ctrl+Return"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(false) }
    Shortcut { sequence: "Ctrl+Enter"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(false) }
    Shortcut { objectName: "runNextShortcut"; sequence: "Shift+Return"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(true) }
    Shortcut { sequence: "Shift+Enter"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(true) }
    Shortcut { objectName: "editCellShortcut"; sequence: "F2"; enabled: win.windowActions && win.selectedIndex >= 0; onActivated: win.editSelectedCell() }
    Shortcut { sequence: "Escape"; enabled: win.windowActions && win.editingKey !== ""; onActivated: win.endEditing(true) }
    Shortcut { sequence: "Ctrl+Z"; enabled: win.windowActions && backend.opened; onActivated: backend.undo() }
    Shortcut { sequence: "Ctrl+Shift+Z"; enabled: win.windowActions && backend.opened; onActivated: backend.redo() }
    Shortcut { sequence: "Up"; enabled: win.cellNavigation; onActivated: win.selectCell(win.selectedIndex - 1, false) }
    Shortcut { sequence: "Down"; enabled: win.cellNavigation; onActivated: win.selectCell(win.selectedIndex + 1, false) }

    Item {
        id: parkedEditor
        visible: false

        ScrollView {
            id: editorViewport
            objectName: "cellEditorViewport"
            parent: win.editedCell ? win.editedCell.editorSlot : parkedEditor
            anchors.fill: parent
            contentWidth: availableWidth
            clip: true
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: true
            background: Rectangle {
                color: theme.background
                border.color: win.line
                radius: Math.min(theme.radius, 4)
            }

            TextArea {
                id: editor
                objectName: "cellEditor"
                Accessible.name: qsTr("Cell Source")
                textFormat: TextEdit.PlainText
                horizontalAlignment: TextEdit.AlignLeft
                wrapMode: TextEdit.WrapAnywhere
                font.family: "monospace"
                selectByMouse: true
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                Material.roundedScale: theme.radius
                background: null

                onTextChanged: {
                    if (!win.populatingEditor && win.editingKey) {
                        // Read the QTextDocument rather than the normalized TextEdit.text.
                        win.populatingEditor = true
                        backend.setEditorSource(win.editingKey, textDocument)
                        if (win.editedCell)
                            win.editorModelSource = win.editedCell.cellSource
                        win.populatingEditor = false
                    }
                }

                function executionKey(event) {
                    return (event.key === Qt.Key_Enter || event.key === Qt.Key_Return)
                           && (event.modifiers === Qt.ShiftModifier || event.modifiers === Qt.ControlModifier
                               || event.modifiers === (Qt.ShiftModifier | Qt.KeypadModifier)
                               || event.modifiers === (Qt.ControlModifier | Qt.KeypadModifier))
                }
                Keys.onShortcutOverride: event => {
                    if (executionKey(event) || event.matches(StandardKey.Undo) || event.matches(StandardKey.Redo))
                        event.accepted = true
                }
                Keys.onPressed: event => {
                    if (executionKey(event)) {
                        win.runSelected(!!(event.modifiers & Qt.ShiftModifier))
                    } else if (event.matches(StandardKey.Undo)) {
                        backend.undo()
                    } else if (event.matches(StandardKey.Redo)) {
                        backend.redo()
                    } else if (event.key === Qt.Key_Tab && event.modifiers === Qt.NoModifier && win.editorKind === "code") {
                        if (selectionStart !== selectionEnd)
                            remove(selectionStart, selectionEnd)
                        insert(cursorPosition, "    ")
                    } else {
                        return
                    }
                    event.accepted = true
                }
            }
        }
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 12
            spacing: 9

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        text: backend.opened ? backend.title : qsTr("Notebook Inspector")
                        textFormat: Text.PlainText
                        font.pixelSize: Math.round(win.font.pixelSize * 1.65)
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: backend.opened
                        text: backend.dirty ? qsTr("Unsaved changes") : backend.path || qsTr("Not saved yet")
                        textFormat: Text.PlainText
                        opacity: 0.74
                        elide: Text.ElideRight
                    }
                }
                Label {
                    visible: backend.opened && !backend.trusted
                    text: qsTr("Execution not approved")
                    color: theme.accent
                }
                ActionButton {
                    objectName: "environmentButton"
                    text: qsTr("Environment")
                    visible: backend.opened
                    checkable: true
                    checked: win.environmentVisible
                    onToggled: win.environmentVisible = checked
                }
                ToolButton {
                    objectName: "helpButton"
                    text: "?"
                    Accessible.name: qsTr("Keyboard Shortcuts")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Keyboard Shortcuts")
                    Material.roundedScale: theme.radius
                    onClicked: win.toggleHelp()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 5

                ActionButton { objectName: "newButton"; text: qsTr("New"); onClicked: backend.requestNew() }
                ActionButton { objectName: "openButton"; text: qsTr("Open…"); onClicked: backend.requestOpen() }
                ActionButton { objectName: "saveButton"; text: qsTr("Save"); enabled: backend.opened; onClicked: backend.save() }
                ActionButton {
                    id: fileButton
                    objectName: "notebookMenuButton"
                    text: qsTr("Notebook ▾")
                    onClicked: fileMenu.open()

                    Menu {
                        id: fileMenu
                        objectName: "notebookMenu"
                        parent: fileButton
                        y: fileButton.height
                        Material.roundedScale: theme.radius
                        ActionMenuItem { text: qsTr("Save As…"); enabled: backend.opened; onTriggered: backend.saveAs() }
                        ActionMenuItem { text: qsTr("Undo"); enabled: backend.opened; onTriggered: backend.undo() }
                        ActionMenuItem { text: qsTr("Redo"); enabled: backend.opened; onTriggered: backend.redo() }
                        MenuSeparator { }
                        ActionMenuItem { text: qsTr("Close Notebook"); enabled: backend.opened; onTriggered: backend.requestClose() }
                        ActionMenuItem { text: qsTr("Quit"); onTriggered: backend.requestQuit() }
                    }
                }
                Item { Layout.fillWidth: true }
                ActionButton {
                    objectName: "runCellButton"
                    text: qsTr("Run Cell")
                    enabled: win.executable && win.currentCell !== null && win.currentCell.cellKind === "code"
                    onClicked: win.runSelected(false)
                }
                ActionButton {
                    objectName: "runAllButton"
                    text: qsTr("Run All")
                    enabled: win.executable && backend.cellTotal > 0
                    onClicked: backend.runAll()
                }
                ActionButton {
                    objectName: "interruptButton"
                    text: qsTr("Interrupt")
                    enabled: backend.running
                    onClicked: backend.interrupt()
                }
                ActionButton {
                    id: kernelButton
                    objectName: "kernelMenuButton"
                    text: qsTr("Kernel ▾")
                    enabled: backend.kernelActive
                    onClicked: kernelMenu.open()

                    Menu {
                        id: kernelMenu
                        parent: kernelButton
                        y: kernelButton.height
                        Material.roundedScale: theme.radius
                        ActionMenuItem { objectName: "restartKernelAction"; text: qsTr("Restart Kernel"); onTriggered: backend.restart() }
                        ActionMenuItem { objectName: "stopKernelAction"; text: qsTr("Stop Kernel"); onTriggered: backend.stopKernel() }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 10
                visible: backend.opened

                Rectangle {
                    Layout.preferredWidth: 184
                    Layout.fillHeight: true
                    color: win.surface
                    radius: theme.radius
                    border.color: win.line

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 9
                        spacing: 7

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Outline")
                            font.bold: true
                            leftPadding: 8
                        }
                        ListView {
                            id: outline
                            objectName: "cellOutline"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: backend.cells
                            currentIndex: win.selectedIndex
                            keyNavigationEnabled: false
                            activeFocusOnTab: true
                            spacing: 3
                            ScrollBar.vertical: ScrollBar { }

                            delegate: ItemDelegate {
                                required property int index
                                required property string cellKind
                                required property string cellLabel
                                width: outline.width
                                height: 47
                                focusPolicy: Qt.NoFocus
                                highlighted: index === win.selectedIndex
                                Material.roundedScale: theme.radius
                                Accessible.name: qsTr("Cell %L1: %2").arg(index + 1).arg(cellLabel || win.kindLabel(cellKind))
                                contentItem: ColumnLayout {
                                    spacing: 3
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("%L1  %2").arg(index + 1).arg(win.kindLabel(cellKind))
                                        elide: Text.ElideRight
                                        opacity: 0.75
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: cellLabel
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                    }
                                }
                                onClicked: {
                                    win.selectCell(index, false)
                                    outline.forceActiveFocus()
                                    win.revealSelection()
                                }
                                onDoubleClicked: Qt.callLater(win.editSelectedCell)
                            }
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5

                        ActionButton {
                            id: addButton
                            objectName: "addCellButton"
                            text: qsTr("Add Cell ▾")
                            onClicked: addMenu.open()

                            Menu {
                                id: addMenu
                                parent: addButton
                                y: addButton.height
                                Material.roundedScale: theme.radius
                                ActionMenuItem { text: qsTr("Python"); onTriggered: backend.addCell("code") }
                                ActionMenuItem { text: qsTr("Markdown"); onTriggered: backend.addCell("markdown") }
                                ActionMenuItem { text: qsTr("Raw"); onTriggered: backend.addCell("raw") }
                            }
                        }
                        ActionButton {
                            objectName: "editCellButton"
                            text: win.editingKey ? qsTr("Show Preview") : qsTr("Edit Cell")
                            enabled: win.selectedIndex >= 0
                            onClicked: win.editingKey ? win.endEditing(true) : win.editSelectedCell()
                        }
                        ActionButton {
                            id: cellButton
                            objectName: "cellMenuButton"
                            text: qsTr("Cell ▾")
                            enabled: win.selectedIndex >= 0
                            onClicked: cellMenu.open()

                            Menu {
                                id: cellMenu
                                objectName: "cellMenu"
                                parent: cellButton
                                y: cellButton.height
                                Material.roundedScale: theme.radius
                                ActionMenuItem { text: qsTr("Move Up"); enabled: win.selectedIndex > 0; onTriggered: win.changeCell("move", -1) }
                                ActionMenuItem { text: qsTr("Move Down"); enabled: win.selectedIndex + 1 < backend.cellTotal; onTriggered: win.changeCell("move", 1) }
                                MenuSeparator { }
                                ActionMenuItem { text: qsTr("Change to Python"); onTriggered: win.changeCell("type", "code") }
                                ActionMenuItem { text: qsTr("Change to Markdown"); onTriggered: win.changeCell("type", "markdown") }
                                ActionMenuItem { text: qsTr("Change to Raw"); onTriggered: win.changeCell("type", "raw") }
                                MenuSeparator { }
                                ActionMenuItem {
                                    objectName: "clearOutputsAction"
                                    text: qsTr("Clear Outputs")
                                    enabled: win.currentCell !== null && win.currentCell.cellHasOutputs
                                    onTriggered: win.changeCell("clear")
                                }
                                ActionMenuItem { objectName: "deleteCellAction"; text: qsTr("Delete Cell"); onTriggered: win.changeCell("delete") }
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: notebook
                            objectName: "notebookCells"
                            anchors.fill: parent
                            clip: true
                            model: backend.cells
                            currentIndex: win.selectedIndex
                            keyNavigationEnabled: false
                            activeFocusOnTab: true
                            spacing: 8
                            cacheBuffer: 150
                            ScrollBar.vertical: ScrollBar { }
                            onCurrentItemChanged: Qt.callLater(win.reconcileSelection)

                            delegate: NotebookCell {
                                id: notebookCell
                                selected: index === win.selectedIndex
                                editing: win.editingKey === cellKey
                                kindLabel: win.kindLabel(cellKind)
                                onCellSourceChanged: win.syncEditor(notebookCell)
                                onCellKindChanged: win.syncEditor(notebookCell)
                                onSelectionRequested: if (!editing) win.selectCell(index, true)
                                onEditingRequested: {
                                    if (!editing) {
                                        win.selectCell(index, true)
                                        Qt.callLater(win.editSelectedCell)
                                    }
                                }
                                onRunRequested: {
                                    win.selectCell(index, true)
                                    backend.runCell(cellKey, false)
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            width: Math.min(300, parent.width - 24)
                            visible: backend.cellTotal === 0
                            text: qsTr("This notebook has no cells. Use Add Cell to start.")
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            opacity: 0.8
                        }
                    }
                }

                EnvironmentPane {
                    objectName: "environmentPane"
                    Layout.preferredWidth: 268
                    Layout.fillHeight: true
                    visible: win.environmentVisible
                    onActionRequested: action => environmentDialog.ask(action)
                    onHideRequested: win.environmentVisible = false
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: !backend.opened
                color: win.surface
                border.color: win.line
                radius: theme.radius

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 44, 475)
                    spacing: 13

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("No notebook open")
                        horizontalAlignment: Text.AlignHCenter
                        font.pixelSize: Math.round(win.font.pixelSize * 1.6)
                        font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Open a Jupyter notebook to inspect its cells and outputs, or create a new one.")
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                        opacity: 0.8
                    }
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 10
                        ActionButton { text: qsTr("Open Notebook…"); onClicked: backend.requestOpen() }
                        ActionButton { text: qsTr("New Notebook"); onClicked: backend.requestNew() }
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.line }
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Label {
                    id: statusLabel
                    objectName: "statusLabel"
                    Layout.fillWidth: true
                    text: backend.status || (backend.running ? qsTr("Running…") : "")
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    ToolTip.visible: statusHover.hovered && truncated
                    ToolTip.text: text
                    HoverHandler { id: statusHover }
                }
                Label {
                    visible: backend.opened
                    text: qsTr("%Ln cells", "", backend.cellTotal)
                    opacity: 0.75
                }
            }
        }
    }

    NotebookDialog {
        id: help
        objectName: "help"
        title: qsTr("Keyboard Shortcuts")
        rightToLeft: win.rightToLeft

        ColumnLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            spacing: 6

            Repeater {
                model: [
                    { keys: "Ctrl+N", action: qsTr("New Notebook") },
                    { keys: "Ctrl+O", action: qsTr("Open Notebook…") },
                    { keys: "Ctrl+S", action: qsTr("Save") },
                    { keys: "Ctrl+Shift+S", action: qsTr("Save As…") },
                    { keys: "Ctrl+E", action: qsTr("Environment") },
                    { keys: "Ctrl+W", action: qsTr("Close Notebook") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") },
                    { keys: "F2", action: qsTr("Edit Cell") },
                    { keys: "Esc", action: qsTr("Show Preview") },
                    { keys: "↑ / ↓", action: qsTr("Select Previous or Next Cell") },
                    { keys: "Ctrl+Enter", action: qsTr("Run Cell") },
                    { keys: "Shift+Enter", action: qsTr("Run Cell and Select Next") },
                    { keys: "Ctrl+Z", action: qsTr("Undo") },
                    { keys: "Ctrl+Shift+Z", action: qsTr("Redo") },
                    { keys: "F1 / Ctrl+?", action: qsTr("Keyboard Shortcuts") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 14
                    Label {
                        Layout.preferredWidth: 130
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                        LayoutMirroring.enabled: false
                    }
                    Label {
                        Layout.fillWidth: true
                        text: modelData.action
                        wrapMode: Text.Wrap
                    }
                }
            }
        }
    }

    NotebookDialog {
        id: discardDialog
        objectName: "discardDialog"
        rightToLeft: win.rightToLeft
        title: qsTr("Save your changes?")
        property bool pending: false

        function ask() { pending = true; open() }
        function decide(action) {
            if (!pending)
                return
            pending = false
            close()
            if (action === "save")
                backend.saveChanges()
            else if (action === "discard")
                backend.discardChanges()
            else
                backend.cancelDiscard()
        }
        onOpened: discardCancel.forceActiveFocus()
        onClosed: if (pending) decide("cancel")

        Label {
            text: qsTr("This notebook has unsaved changes. Discarding them cannot be undone.")
            wrapMode: Text.Wrap
            LayoutMirroring.enabled: win.rightToLeft
        }
        footer: RowLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Item { Layout.fillWidth: true }
            ActionButton { id: discardCancel; text: qsTr("Cancel"); onClicked: discardDialog.decide("cancel") }
            ActionButton { objectName: "discardChangesButton"; text: qsTr("Discard"); onClicked: discardDialog.decide("discard") }
            ActionButton { objectName: "saveChangesButton"; text: qsTr("Save"); Layout.rightMargin: 12; onClicked: discardDialog.decide("save") }
        }
    }

    NotebookDialog {
        id: trustDialog
        objectName: "trustDialog"
        rightToLeft: win.rightToLeft
        title: qsTr("Allow notebook code to run?")
        property bool pending: false

        function ask() { pending = true; open() }
        function decide(allow) {
            if (!pending)
                return
            pending = false
            close()
            if (allow)
                backend.allowExecution()
            else
                backend.cancelExecution()
        }
        onOpened: trustCancel.forceActiveFocus()
        onClosed: if (pending) decide(false)

        Label {
            text: qsTr("Python cells run with your user permissions. They can read or change files and access the network. Only run code from a notebook you trust.")
            wrapMode: Text.Wrap
            LayoutMirroring.enabled: win.rightToLeft
        }
        footer: RowLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Item { Layout.fillWidth: true }
            ActionButton { id: trustCancel; text: qsTr("Cancel"); onClicked: trustDialog.decide(false) }
            ActionButton { objectName: "allowExecutionButton"; text: qsTr("Allow Execution"); Layout.rightMargin: 12; onClicked: trustDialog.decide(true) }
        }
    }

    NotebookDialog {
        id: environmentDialog
        objectName: "environmentDialog"
        rightToLeft: win.rightToLeft
        property string action: ""
        readonly property bool needsValue: action === "add" || action === "remove" || action === "python"

        function ask(operation) {
            action = operation
            environmentValue.clear()
            open()
        }
        function apply() {
            const value = environmentValue.text.trim()
            if (needsValue && !value)
                return
            close()
            switch (action) {
            case "prepare": backend.prepareEnvironment(); break
            case "sync": backend.syncEnvironment(); break
            case "add": backend.addDependency(value); break
            case "remove": backend.removeDependency(value); break
            case "python": backend.selectPython(value); break
            }
        }

        title: {
            switch (action) {
            case "prepare": return qsTr("Prepare Environment")
            case "sync": return qsTr("Sync Environment")
            case "add": return qsTr("Add Dependency")
            case "remove": return qsTr("Remove Dependency")
            default: return qsTr("Choose Python Version")
            }
        }
        onOpened: needsValue ? environmentValue.forceActiveFocus() : environmentCancel.forceActiveFocus()

        ColumnLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            spacing: 10

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: {
                    if (backend.managedEnvironment)
                        return qsTr("This changes the notebook’s managed environment and can download dependencies or Python.")
                    switch (environmentDialog.action) {
                    case "prepare":
                    case "sync": return qsTr("This can update the existing project’s environment and uv.lock.")
                    case "python": return qsTr("This changes the existing project’s Python pin and can update its environment and uv.lock.")
                    default: return qsTr("This changes the existing project’s pyproject.toml and can update its environment and uv.lock.")
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: backend.environmentPath.length > 0
                text: qsTr("Environment path: %1").arg(backend.environmentPath)
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                opacity: 0.8
            }
            TextField {
                id: environmentValue
                objectName: "environmentValueField"
                Layout.fillWidth: true
                visible: environmentDialog.needsValue
                selectByMouse: true
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                Material.roundedScale: theme.radius
                placeholderText: environmentDialog.action === "python" ? qsTr("Python version (for example, 3.12)")
                                 : environmentDialog.action === "remove" ? qsTr("Package name") : qsTr("Package or dependency specifier")
                onAccepted: environmentDialog.apply()
            }
        }
        footer: RowLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Item { Layout.fillWidth: true }
            ActionButton { id: environmentCancel; text: qsTr("Cancel"); onClicked: environmentDialog.close() }
            ActionButton {
                objectName: "confirmEnvironmentButton"
                text: qsTr("Continue")
                Layout.rightMargin: 12
                enabled: !environmentDialog.needsValue || environmentValue.text.trim().length > 0
                onClicked: environmentDialog.apply()
            }
        }
    }

    NotebookDialog {
        id: inputDialog
        objectName: "kernelInputDialog"
        rightToLeft: win.rightToLeft
        title: qsTr("Notebook Input")
        property string prompt: ""
        property bool secret: false
        property bool pending: false

        function ask(message, hideValue) {
            prompt = message
            secret = hideValue
            inputValue.clear()
            pending = true
            open()
        }
        function decide(submit) {
            if (!pending)
                return
            pending = false
            const value = submit ? inputValue.text : ""
            inputValue.clear()
            close()
            if (submit)
                backend.submitInput(value)
            else
                backend.cancelInput()
        }
        onOpened: inputValue.forceActiveFocus()
        onClosed: if (pending) decide(false)

        ColumnLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            spacing: 10

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(160, inputPrompt.implicitHeight)
                visible: inputDialog.prompt.length > 0
                contentWidth: availableWidth
                clip: true
                Label {
                    id: inputPrompt
                    text: inputDialog.prompt
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                }
            }
            TextField {
                id: inputValue
                objectName: "kernelInputField"
                Layout.fillWidth: true
                echoMode: inputDialog.secret ? TextInput.Password : TextInput.Normal
                placeholderText: inputDialog.secret ? qsTr("Password") : qsTr("Input")
                Material.roundedScale: theme.radius
                onAccepted: inputDialog.decide(true)
            }
        }
        footer: RowLayout {
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: inputDialog.decide(false) }
            ActionButton { objectName: "submitInputButton"; text: qsTr("Submit"); Layout.rightMargin: 12; onClicked: inputDialog.decide(true) }
        }
    }
}
