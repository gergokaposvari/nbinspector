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
    palette.window: theme.background
    palette.windowText: theme.foreground
    palette.base: theme.colors.editor
    palette.text: theme.foreground
    palette.highlight: theme.colors.selection
    palette.highlightedText: theme.foreground
    palette.placeholderText: theme.colors.muted

    readonly property bool opened: backend.opened
    readonly property int selectedIndex: backend.selected
    readonly property bool kernelRunning: backend.running
    readonly property bool executable: opened && !kernelRunning && !backend.environmentBusy
    readonly property bool modalQuestion: discardDialog.visible || trustDialog.visible || environmentDialog.visible || inputDialog.visible
    readonly property bool menusOpen: notebookMenu.visible || addMenu.visible
                                      || (currentCell !== null && currentCell.menuVisible)
                                      || (environmentVisible && environmentPane.menuVisible)
    readonly property bool windowActions: !modalQuestion && !help.visible && !menusOpen
    readonly property var highlightColors: theme.colors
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

    component NotebookMenu: Menu {
        Material.background: theme.colors.toolbar
        Material.roundedScale: theme.radius
    }

    component BrandMark: Rectangle {
        implicitWidth: 38
        implicitHeight: 38
        radius: theme.radius
        color: theme.colors.accentSoft
        border.color: theme.colors.border

        Text {
            anchors.centerIn: parent
            text: "[·]"
            color: theme.accent
            font.pixelSize: Math.round(win.font.pixelSize * 1.24)
            font.family: "monospace"
            font.bold: true
        }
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
        if (selectedIndex >= 0 && selectedIndex < notebook.count)
            notebook.positionViewAtIndex(selectedIndex, ListView.Contain)
    }

    function addCell(kind) {
        backend.addCell(kind)
        notebook.forceLayout()
        Qt.callLater(win.editSelectedCell)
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
            const wasCode = editorKind === "code"
            editorKind = cell.cellKind
            if (wasCode || editorKind === "code")
                backend.highlightPython(editor.textDocument, editorKind === "code", highlightColors)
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
        if (editorKind === "code")
            backend.highlightPython(editor.textDocument, false, highlightColors)
        editorKind = ""
        populatingEditor = true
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

    function toggleHelp() {
        if (help.opened)
            help.close()
        else
            help.open()
    }

    onOpenedChanged: {
        if (opened)
            Qt.callLater(() => { if (win.opened && !win.modalQuestion) notebook.forceActiveFocus() })
        else
            environmentVisible = false
    }
    onHighlightColorsChanged: {
        if (editorKind === "code")
            backend.highlightPython(editor.textDocument, true, highlightColors)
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
    Shortcut { objectName: "helpShortcut"; sequence: "F1"; enabled: !win.modalQuestion && !win.menusOpen; onActivated: win.toggleHelp() }
    Shortcut { sequence: "Ctrl+?"; enabled: !win.modalQuestion && !win.menusOpen; onActivated: win.toggleHelp() }
    Shortcut { objectName: "runShortcut"; sequence: "Ctrl+Return"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(false) }
    Shortcut { sequence: "Ctrl+Enter"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(false) }
    Shortcut { objectName: "runNextShortcut"; sequence: "Shift+Return"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(true) }
    Shortcut { sequence: "Shift+Enter"; enabled: win.windowActions && win.executable; onActivated: win.runSelected(true) }
    Shortcut { objectName: "editCellShortcut"; sequence: "F2"; enabled: win.windowActions && win.selectedIndex >= 0; onActivated: win.editSelectedCell() }
    Shortcut { sequence: "Escape"; enabled: win.windowActions && win.editingKey !== ""; onActivated: win.endEditing(true) }
    Shortcut { sequence: "Ctrl+Z"; enabled: win.windowActions && backend.opened; onActivated: backend.undo() }
    Shortcut { sequence: "Ctrl+Shift+Z"; enabled: win.windowActions && backend.opened; onActivated: backend.redo() }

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
            background: Rectangle {
                color: theme.colors.editor
                border.color: editor.activeFocus ? theme.accent : theme.colors.border
                radius: theme.radius
            }

            TextArea {
                id: editor
                objectName: "cellEditor"
                Accessible.name: qsTr("Cell Source")
                textFormat: TextEdit.PlainText
                horizontalAlignment: TextEdit.AlignLeft
                wrapMode: TextEdit.WrapAnywhere
                font.family: "monospace"
                padding: 11
                color: theme.foreground
                selectionColor: theme.colors.selection
                selectedTextColor: theme.foreground
                selectByMouse: true
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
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

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 66
            color: theme.colors.toolbar

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 12

                BrandMark { }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: win.opened ? backend.title : qsTr("Notebook Inspector")
                        textFormat: Text.PlainText
                        font.pixelSize: Math.round(win.font.pixelSize * 1.26)
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        text: win.opened ? (backend.dirty ? qsTr("Unsaved changes") : backend.path || qsTr("Not saved yet"))
                                         : qsTr("Jupyter notebooks")
                        textFormat: Text.PlainText
                        color: backend.dirty ? theme.colors.amber : theme.colors.muted
                        font.pixelSize: Math.max(11, win.font.pixelSize - 2)
                        elide: Text.ElideRight
                    }
                }

                NotebookButton {
                    objectName: "runCellButton"
                    visible: win.opened
                    emphasis: NotebookButton.Primary
                    text: win.kernelRunning ? qsTr("Interrupt") : qsTr("Run Cell")
                    enabled: win.kernelRunning || (win.executable && win.currentCell !== null
                             && win.currentCell.index === win.selectedIndex && win.currentCell.cellKind === "code")
                    onClicked: win.kernelRunning ? backend.interrupt() : win.runSelected(false)
                }

                NotebookButton {
                    id: notebookMenuButton
                    objectName: "notebookMenuButton"
                    text: "⋯"
                    font.pixelSize: 20
                    Accessible.name: qsTr("Notebook Menu")
                    ToolTip.visible: hovered && !notebookMenu.opened
                    ToolTip.text: Accessible.name
                    onClicked: notebookMenu.open()

                    NotebookMenu {
                        id: notebookMenu
                        objectName: "notebookMenu"
                        y: notebookMenuButton.height + 4

                        NotebookMenu {
                            title: qsTr("File")
                            MenuItem { text: qsTr("New Notebook"); onTriggered: backend.requestNew() }
                            MenuItem { text: qsTr("Open Notebook…"); onTriggered: backend.requestOpen() }
                            MenuSeparator { }
                            MenuItem { text: qsTr("Save"); enabled: win.opened; onTriggered: backend.save() }
                            MenuItem { text: qsTr("Save As…"); enabled: win.opened; onTriggered: backend.saveAs() }
                            MenuSeparator { }
                            MenuItem { text: qsTr("Close Notebook"); enabled: win.opened; onTriggered: backend.requestClose() }
                            MenuItem { text: qsTr("Quit"); onTriggered: backend.requestQuit() }
                        }

                        NotebookMenu {
                            title: qsTr("Edit")
                            enabled: win.opened && !win.kernelRunning
                            MenuItem { text: qsTr("Undo"); onTriggered: backend.undo() }
                            MenuItem { text: qsTr("Redo"); onTriggered: backend.redo() }
                        }

                        NotebookMenu {
                            title: qsTr("Kernel")
                            enabled: win.opened
                            MenuItem {
                                objectName: "runAllButton"
                                text: qsTr("Run All")
                                enabled: win.executable && backend.cellTotal > 0
                                onTriggered: backend.runAll()
                            }
                            MenuSeparator { }
                            MenuItem {
                                objectName: "interruptButton"
                                text: qsTr("Interrupt")
                                enabled: win.kernelRunning
                                onTriggered: backend.interrupt()
                            }
                            MenuItem {
                                objectName: "restartKernelAction"
                                text: qsTr("Restart Kernel")
                                enabled: backend.kernelActive
                                onTriggered: backend.restart()
                            }
                            MenuItem {
                                objectName: "stopKernelAction"
                                text: qsTr("Stop Kernel")
                                enabled: backend.kernelActive
                                onTriggered: backend.stopKernel()
                            }
                        }

                        MenuItem {
                            objectName: "environmentButton"
                            text: qsTr("Environment")
                            enabled: win.opened
                            checkable: true
                            checked: win.environmentVisible
                            onTriggered: win.environmentVisible = !win.environmentVisible
                        }

                        MenuSeparator { }

                        NotebookMenu {
                            title: qsTr("Appearance")
                            MenuItem {
                                id: currentThemeItem
                                text: qsTr("Theme: %1").arg(theme.name)
                                enabled: false
                                contentItem: Label {
                                    text: currentThemeItem.text
                                    textFormat: Text.PlainText
                                    color: theme.colors.muted
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                            MenuSeparator { }
                            MenuItem { text: qsTr("Import Theme…"); onTriggered: theme.chooseOverride() }
                            MenuItem {
                                text: qsTr("Use Default Theme")
                                enabled: theme.overridden || theme.problem.length > 0
                                onTriggered: theme.reset()
                            }
                        }

                        MenuItem { text: qsTr("Keyboard Shortcuts"); onTriggered: win.toggleHelp() }
                    }
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: theme.colors.border
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            visible: win.opened

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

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
                        Accessible.name: qsTr("Notebook Cells")
                        spacing: 10
                        cacheBuffer: 150
                        header: Item { height: 18 }
                        footer: Item { height: 14 }
                        ScrollBar.vertical: ScrollBar { }
                        onCurrentItemChanged: Qt.callLater(win.reconcileSelection)

                        Keys.onPressed: event => {
                            if (!win.windowActions || editor.activeFocus || event.modifiers !== Qt.NoModifier)
                                return
                            switch (event.key) {
                            case Qt.Key_Up: win.selectCell(win.selectedIndex - 1, false); break
                            case Qt.Key_Down: win.selectCell(win.selectedIndex + 1, false); break
                            case Qt.Key_Return:
                            case Qt.Key_Enter: win.editSelectedCell(); break
                            case Qt.Key_Insert: addMenu.open(); break
                            default: return
                            }
                            event.accepted = true
                        }

                        delegate: NotebookCell {
                            id: notebookCell
                            selected: index === win.selectedIndex
                            editing: win.editingKey === cellKey
                            kindLabel: win.kindLabel(cellKind)
                            onCellSourceChanged: win.syncEditor(notebookCell)
                            onCellKindChanged: win.syncEditor(notebookCell)
                            onSelectionRequested: if (!editing) win.selectCell(index, true)
                            onEditingRequested: {
                                if (editing) {
                                    win.endEditing(true)
                                } else {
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

                    ColumnLayout {
                        anchors.centerIn: parent
                        width: Math.min(390, parent.width - 44)
                        spacing: 7
                        visible: backend.cellTotal === 0

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("This notebook has no cells.")
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            font.pixelSize: Math.round(win.font.pixelSize * 1.28)
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Add a Python, Markdown, or raw cell to get started.")
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: theme.colors.muted
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 48
                    color: theme.colors.background

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: theme.colors.border
                    }

                    RowLayout {
                        anchors.centerIn: parent
                        spacing: 4

                        NotebookButton {
                            id: addButton
                            objectName: "addCellButton"
                            emphasis: NotebookButton.Secondary
                            text: qsTr("+ Add Cell")
                            onClicked: addMenu.open()

                            NotebookMenu {
                                id: addMenu
                                y: -height - 5
                                MenuItem { text: qsTr("Python"); onTriggered: win.addCell("code") }
                                MenuItem { text: qsTr("Markdown"); onTriggered: win.addCell("markdown") }
                                MenuItem { text: qsTr("Raw"); onTriggered: win.addCell("raw") }
                            }
                        }
                        Label {
                            visible: win.selectedIndex >= 0
                            text: qsTr("After cell %L1").arg(win.selectedIndex + 1)
                            color: theme.colors.muted
                            leftPadding: 8
                            rightPadding: 8
                        }
                    }
                }
            }

            EnvironmentPane {
                id: environmentPane
                objectName: "environmentPane"
                Layout.preferredWidth: 292
                Layout.fillHeight: true
                visible: win.environmentVisible
                onActionRequested: action => environmentDialog.ask(action)
                onHideRequested: {
                    win.environmentVisible = false
                    notebook.forceActiveFocus()
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !win.opened

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 44, 475)
                height: welcome.implicitHeight + 62
                radius: theme.radius
                color: theme.colors.surface
                border.color: theme.colors.border

                ColumnLayout {
                    id: welcome
                    anchors.centerIn: parent
                    width: parent.width - 52
                    spacing: 10

                    BrandMark { Layout.alignment: Qt.AlignHCenter; Layout.bottomMargin: 5 }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("No notebook open")
                        horizontalAlignment: Text.AlignHCenter
                        font.pixelSize: Math.round(win.font.pixelSize * 1.65)
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Open a Jupyter notebook to inspect its cells and outputs, or create a new one.")
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                        color: theme.colors.muted
                    }
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 6
                        spacing: 8

                        NotebookButton {
                            objectName: "openButton"
                            text: qsTr("Open Notebook…")
                            emphasis: NotebookButton.Primary
                            onClicked: backend.requestOpen()
                        }
                        NotebookButton {
                            objectName: "newButton"
                            text: qsTr("New Notebook")
                            emphasis: NotebookButton.Secondary
                            onClicked: backend.requestNew()
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 33
            color: theme.colors.toolbar

            Rectangle {
                width: parent.width
                height: 1
                color: theme.colors.border
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 14

                Label {
                    id: statusLabel
                    objectName: "statusLabel"
                    Layout.fillWidth: true
                    text: theme.problem || backend.status || (win.kernelRunning ? qsTr("Running…") : "")
                    textFormat: Text.PlainText
                    color: theme.problem ? theme.colors.amber : theme.colors.muted
                    elide: Text.ElideRight
                    HoverHandler { id: statusHover }
                    ToolTip {
                        visible: statusHover.hovered && statusLabel.truncated
                        width: Math.min(win.width - 40, 480)
                        contentItem: Label {
                            text: statusLabel.text
                            textFormat: Text.PlainText
                            wrapMode: Text.WrapAnywhere
                        }
                    }
                }

                Label {
                    visible: win.opened && !backend.trusted
                    text: qsTr("Execution not approved")
                    color: theme.colors.amber
                }

                Label {
                    visible: win.opened
                    text: backend.cellTotal === 1 ? qsTr("1 cell") : qsTr("%L1 cells").arg(backend.cellTotal)
                    color: theme.colors.muted
                }
            }
        }
    }

    NotebookDialog {
        id: help
        objectName: "help"
        title: qsTr("Keyboard Shortcuts")

        ColumnLayout {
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
                    { keys: "Enter / F2", action: qsTr("Edit Cell") },
                    { keys: "Esc", action: qsTr("Show Preview") },
                    { keys: "↑ / ↓", action: qsTr("Select Previous or Next Cell") },
                    { keys: "Insert", action: qsTr("+ Add Cell") },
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
        }
        footer: RowLayout {
            Item { Layout.fillWidth: true }
            NotebookButton { id: discardCancel; text: qsTr("Cancel"); Layout.alignment: Qt.AlignTop; onClicked: discardDialog.decide("cancel") }
            NotebookButton { objectName: "discardChangesButton"; text: qsTr("Discard"); Layout.alignment: Qt.AlignTop; onClicked: discardDialog.decide("discard") }
            NotebookButton {
                objectName: "saveChangesButton"
                text: qsTr("Save")
                emphasis: NotebookButton.Primary
                Layout.rightMargin: 16
                Layout.bottomMargin: 14
                Layout.alignment: Qt.AlignTop
                onClicked: discardDialog.decide("save")
            }
        }
    }

    NotebookDialog {
        id: trustDialog
        objectName: "trustDialog"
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
        }
        footer: RowLayout {
            Item { Layout.fillWidth: true }
            NotebookButton { id: trustCancel; text: qsTr("Cancel"); Layout.alignment: Qt.AlignTop; onClicked: trustDialog.decide(false) }
            NotebookButton {
                objectName: "allowExecutionButton"
                text: qsTr("Allow Execution")
                emphasis: NotebookButton.Primary
                Layout.rightMargin: 16
                Layout.bottomMargin: 14
                Layout.alignment: Qt.AlignTop
                onClicked: trustDialog.decide(true)
            }
        }
    }

    NotebookDialog {
        id: environmentDialog
        objectName: "environmentDialog"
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
            spacing: 10

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: {
                    if (backend.managedEnvironment) {
                        if (environmentDialog.action === "prepare")
                            return qsTr("This scans Python imports and adds only recognized distributions to the notebook’s managed uv environment. Unrecognized import names are not installed. This can download dependencies or Python.")
                        return qsTr("This changes the notebook’s managed environment and can download dependencies or Python.")
                    }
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
            Item { Layout.fillWidth: true }
            NotebookButton { id: environmentCancel; text: qsTr("Cancel"); Layout.alignment: Qt.AlignTop; onClicked: environmentDialog.close() }
            NotebookButton {
                objectName: "confirmEnvironmentButton"
                text: qsTr("Continue")
                emphasis: NotebookButton.Primary
                Layout.rightMargin: 16
                Layout.bottomMargin: 14
                Layout.alignment: Qt.AlignTop
                enabled: !environmentDialog.needsValue || environmentValue.text.trim().length > 0
                onClicked: environmentDialog.apply()
            }
        }
    }

    NotebookDialog {
        id: inputDialog
        objectName: "kernelInputDialog"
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
            Item { Layout.fillWidth: true }
            NotebookButton { text: qsTr("Cancel"); Layout.alignment: Qt.AlignTop; onClicked: inputDialog.decide(false) }
            NotebookButton {
                objectName: "submitInputButton"
                text: qsTr("Submit")
                emphasis: NotebookButton.Primary
                Layout.rightMargin: 16
                Layout.bottomMargin: 14
                Layout.alignment: Qt.AlignTop
                onClicked: inputDialog.decide(true)
            }
        }
    }
}
