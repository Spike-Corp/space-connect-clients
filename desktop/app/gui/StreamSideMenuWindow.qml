import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import QtQuick.Controls.Material 2.15
import QtQuick.Layouts 1.15

// In-stream side menu (every session, owner or guest): Windows keys, screen
// mode, macOS keyboard, session, shortcuts and, for the owner only, guests.
Window {
    id: menu
    property var session
    property bool reducedMotion: false
    // macOS shows Cmd/Option names, the Cmd->Ctrl toggle and the Cmd+Shift+M shortcut.
    property bool macOS: Qt.platform.os === "osx" || Qt.platform.os === "macos"
    readonly property var controller: session ? session.streamGuests : null
    readonly property bool guestsAvailable: !!controller && controller.ownerSession
    readonly property bool opened: session ? session.streamMenuOpen : false
    readonly property rect bounds: session ? session.streamMenuBounds : Qt.rect(0, 0, 0, 0)
    readonly property bool userHidden: session ? session.streamGuestMenuHidden : false
    readonly property bool confirming: guestsAvailable && controller.confirmationName.length > 0
    readonly property real bodyPointSize: Math.max(11, Qt.application.font.pointSize)
    readonly property var keyCombos: session && session.streamKeyCombos ? session.streamKeyCombos : []
    readonly property int windowMode: session && session.streamWindowMode !== undefined ? session.streamWindowMode : 2
    readonly property bool exclusiveAvailable: session && session.exclusiveFullscreenAvailable !== undefined
                                               ? session.exclusiveFullscreenAvailable : !macOS
    // Moonlight's special combos are physical Ctrl+Alt+Shift (Ctrl+Option+Shift on a Mac).
    readonly property string comboPrefix: macOS ? "Ctrl+Option+Shift+" : "Ctrl+Alt+Shift+"
    readonly property string hideShortcutText: macOS ? "Cmd+Shift+M" : "Ctrl+Alt+Shift+H"
    property string lastSent: ""
    property bool editingCustomKeys: false
    readonly property var customKeys: session && session.customKeys ? session.customKeys : []
    transientParent: null
    title: qsTr("Space Connect — Menu")
    color: "transparent"
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
           | (opened ? 0 : Qt.WindowDoesNotAcceptFocus)
    width: opened ? Math.min(360, Math.max(48, bounds.width - 32)) : 48
    height: opened ? Math.min(640, Math.max(48, bounds.height - 32)) : 48
    x: bounds.x + bounds.width - width - 16
    y: bounds.y + 16
    visible: !!session && session.streamMenuVisible && !userHidden && bounds.width >= 80 && bounds.height >= 80
    Material.theme: Material.Dark
    Material.accent: brand.purple
    BrandTheme { id: brand }

    function focusPanel() {
        if (visible && opened) {
            raise()
            requestActivate()
            closeButton.forceActiveFocus()
        }
    }
    function keepOnTop() {
        // macOS: join fullscreen Spaces and stay above the SDL stream window.
        if (visible && session && session.prepareStreamMenuWindow) session.prepareStreamMenuWindow(menu)
    }
    function sendCombo(combo) {
        if (!session) return
        lastSent = combo.keys
        session.sendStreamKeyCombo(combo.index)
        // Give keyboard and mouse back to the stream so the result can be used right away.
        session.closeStreamMenu(true)
    }
    function sendCustom(key) {
        if (!session) return
        lastSent = key.keys
        session.sendStreamCustomKey(key.index)
        session.closeStreamMenu(true)
    }
    onOpenedChanged: { if (opened) Qt.callLater(focusPanel); Qt.callLater(keepOnTop) }
    onVisibleChanged: { if (visible && opened) Qt.callLater(focusPanel); Qt.callLater(keepOnTop) }
    onActiveChanged: if (session) session.setStreamMenuFocused(active)
    onClosing: function(close) {
        close.accepted = false
        if (session) session.closeStreamMenu(true)
    }

    component BodyText: Label {
        font.family: "Inter"
        font.pointSize: menu.bodyPointSize
        color: brand.foreground
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }
    component SectionTitle: BodyText {
        width: parent ? parent.width : implicitWidth
        font.family: brand.headingFont
        font.pointSize: menu.bodyPointSize + 2
        topPadding: 6
    }
    component MenuButton: Button {
        id: button
        property bool selected: false
        property string hint: ""
        implicitHeight: Math.max(48, buttonColumn.implicitHeight + 16)
        font.family: "Inter"
        font.pointSize: menu.bodyPointSize
        contentItem: Column {
            id: buttonColumn
            spacing: 2
            Text {
                width: parent.width
                text: button.text
                font: button.font
                color: button.enabled ? brand.foreground : brand.muted
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
            }
            Text {
                width: parent.width
                visible: button.hint.length > 0
                text: button.hint
                font.family: "Inter"
                font.pointSize: Math.max(9, menu.bodyPointSize - 2)
                color: brand.muted
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
            }
        }
        background: Rectangle {
            radius: 10
            color: button.down ? Qt.tint(brand.surface, "#334572fa")
                               : button.selected ? Qt.tint(brand.surface, "#33a482fa") : brand.surface
            border.color: button.activeFocus || button.hovered || button.selected ? brand.purple : brand.border
        }
    }
    component ShortcutRow: RowLayout {
        property string action
        property string keys
        width: parent ? parent.width : implicitWidth
        BodyText { text: parent.action; Layout.fillWidth: true; color: brand.muted }
        BodyText { text: parent.keys; wrapMode: Text.NoWrap }
    }

    FocusScope {
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: {
            if (menu.confirming) menu.controller.cancelDisconnect()
            else if (menu.session) menu.session.closeStreamMenu(true)
        }
        // While this window has focus the SDL hotkeys cannot see the keys.
        // On macOS Qt reads "Ctrl" as Cmd and "Meta" as the physical Control key.
        Shortcut {
            sequence: menu.macOS ? "Meta+Alt+Shift+O" : "Ctrl+Alt+Shift+O"
            enabled: menu.opened && menu.active
            onActivated: menu.session.closeStreamMenu(true)
        }
        Shortcut {
            sequences: menu.macOS ? ["Ctrl+Shift+M", "Meta+Alt+Shift+H"] : ["Ctrl+Alt+Shift+H"]
            enabled: menu.opened && menu.active
            onActivated: menu.session.toggleStreamMenuHidden()
        }
        ToolButton {
            objectName: "streamMenuHandle"
            visible: !menu.opened
            width: 48
            height: 48
            icon.source: Qt.resolvedUrl("../res/icons/adjustments-horizontal.svg")
            icon.color: brand.foreground
            icon.width: 26
            icon.height: 26
            Accessible.name: qsTr("Stream menu")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Stream menu · %1 · hide: %2").arg(menu.comboPrefix + "O").arg(menu.hideShortcutText)
            ToolTip.delay: 600
            onClicked: menu.session.toggleStreamMenu()
            background: Rectangle {
                radius: 24
                border.width: 1
                border.color: brand.purple
                gradient: Gradient {
                    GradientStop { position: 0; color: Qt.tint(brand.surface, Qt.rgba(brand.blue.r, brand.blue.g, brand.blue.b, 0.25)) }
                    GradientStop { position: 1; color: Qt.tint(brand.surface, Qt.rgba(brand.purple.r, brand.purple.g, brand.purple.b, 0.2)) }
                }
            }
        }
        Rectangle {
            id: panel
            objectName: "streamMenuPanel"
            anchors.fill: parent
            visible: menu.opened
            color: Qt.rgba(brand.surface.r, brand.surface.g, brand.surface.b, 0.97)
            radius: 16
            border.color: brand.purple
            opacity: menu.opened ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: menu.reducedMotion ? 0 : 150 } }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Image {
                        source: Qt.resolvedUrl("../res/spacecloud_wordmark.png")
                        Layout.preferredWidth: 110
                        Layout.preferredHeight: 40
                        fillMode: Image.PreserveAspectFit
                        Accessible.name: "Space Connect"
                        Accessible.role: Accessible.Graphic
                    }
                    Item { Layout.fillWidth: true }
                    MenuButton {
                        id: closeButton
                        objectName: "streamMenuClose"
                        Layout.preferredWidth: 48
                        text: "×"
                        Accessible.name: qsTr("Close")
                        onClicked: menu.session.closeStreamMenu(true)
                    }
                }
                ScrollView {
                    id: scroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 0
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    Column {
                        id: sections
                        width: scroll.availableWidth
                        spacing: 10

                        // ---- My keys (user-defined, saved in the preferences) ----
                        SectionTitle { text: qsTr("My keys"); visible: !menu.confirming }
                        Grid {
                            visible: !menu.confirming && menu.customKeys.length > 0
                            width: parent.width
                            columns: 2
                            spacing: 8
                            Repeater {
                                objectName: "customKeysList"
                                model: menu.customKeys
                                delegate: MenuButton {
                                    objectName: "customKey_" + modelData.index
                                    width: (sections.width - 8) / 2
                                    text: modelData.label
                                    hint: modelData.name.length > 0 ? modelData.keys : ""
                                    Accessible.name: modelData.label + " (" + modelData.keys + ")"
                                    onClicked: menu.sendCustom(modelData)
                                }
                            }
                        }
                        MenuButton {
                            objectName: "customKeysEditToggle"
                            width: parent.width
                            visible: !menu.confirming
                            text: menu.editingCustomKeys ? qsTr("Done editing") : (menu.customKeys.length > 0 ? qsTr("Edit my keys") : qsTr("Create a key"))
                            onClicked: menu.editingCustomKeys = !menu.editingCustomKeys
                        }
                        Loader {
                            objectName: "customKeysEditorLoader"
                            width: parent.width
                            active: menu.editingCustomKeys && !menu.confirming
                            visible: active
                            sourceComponent: CustomKeyEditor {
                                width: sections.width
                                store: menu.session
                                macOS: menu.macOS
                                bodyPointSize: menu.bodyPointSize
                                foreground: brand.foreground
                                muted: brand.muted
                                danger: brand.danger
                                Component.onCompleted: if (menu.customKeys.length === 0) startEdit(-1)
                            }
                        }

                        // ---- Guests (owner only) ----
                        Column {
                            objectName: "streamGuestsSection"
                            width: parent.width
                            spacing: 10
                            visible: menu.guestsAvailable
                            SectionTitle {
                                text: menu.confirming ? qsTr("Disconnect %1?").arg(menu.controller.confirmationName) : qsTr("Guests")
                            }
                            BodyText {
                                width: parent.width
                                visible: menu.confirming
                                text: qsTr("This temporarily disconnects your friend's devices. They can reconnect. Your session, friendship and VM are preserved.")
                            }
                            BusyIndicator {
                                objectName: "streamGuestsBusy"
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 36
                                height: 36
                                visible: running
                                running: menu.guestsAvailable && menu.controller.busy
                                Accessible.name: qsTr("Loading guests")
                            }
                            BodyText {
                                objectName: "streamGuestsError"
                                width: parent.width
                                visible: text.length > 0
                                text: menu.guestsAvailable ? menu.controller.errorMessage : ""
                                color: brand.danger
                            }
                            BodyText {
                                objectName: "streamGuestsPartial"
                                width: parent.width
                                visible: menu.guestsAvailable && menu.controller.partialResult.requested !== undefined
                                text: !visible ? "" : qsTr("Requested: %1 · Already disconnected: %2 · Failed: %3 · Not attempted: %4")
                                    .arg(menu.controller.partialResult.requested).arg(menu.controller.partialResult.alreadyDisconnected)
                                    .arg(menu.controller.partialResult.failed).arg(menu.controller.partialResult.notAttempted)
                            }
                            BodyText {
                                width: parent.width
                                text: menu.guestsAvailable ? menu.controller.notice : ""
                                visible: text.length > 0 && !menu.confirming
                            }
                            BodyText {
                                width: parent.width
                                visible: menu.guestsAvailable && menu.controller.loaded && !menu.controller.busy
                                         && menu.controller.guests.length === 0 && !menu.confirming
                                text: qsTr("No identified guests are connected.")
                            }
                            Repeater {
                                objectName: "streamGuestsList"
                                model: menu.guestsAvailable && !menu.confirming && !menu.controller.busy
                                       && !menu.controller.errorMessage ? menu.controller.guests : []
                                delegate: MenuButton {
                                    objectName: "streamGuest_" + modelData.userId
                                    width: parent.width
                                    implicitHeight: Math.max(64, summary.implicitHeight + 20)
                                    Accessible.name: qsTr("Disconnect %1?").arg(modelData.displayName)
                                    onClicked: menu.controller.requestDisconnect(modelData.userId)
                                    contentItem: Column {
                                        id: summary
                                        spacing: 4
                                        BodyText {
                                            width: parent.width
                                            text: modelData.displayName
                                            wrapMode: Text.NoWrap
                                            elide: Text.ElideRight
                                        }
                                        BodyText {
                                            width: parent.width
                                            text: qsTr("%n device(s)", "", modelData.devices.length)
                                            color: brand.muted
                                        }
                                    }
                                }
                            }
                            BodyText {
                                width: parent.width
                                visible: menu.guestsAvailable && menu.controller.loaded && menu.controller.unidentifiedCount > 0 && !menu.confirming
                                text: menu.guestsAvailable ? qsTr("%n unidentified connection(s). Ask your friend to reconnect with the updated app.",
                                                                  "", menu.controller.unidentifiedCount) : ""
                                color: brand.muted
                            }
                            MenuButton {
                                objectName: "streamGuestsRefresh"
                                width: parent.width
                                visible: !menu.confirming
                                enabled: menu.guestsAvailable && !menu.controller.busy
                                text: qsTr("Refresh")
                                onClicked: menu.controller.refresh()
                            }
                        }

                        // ---- Windows keys ----
                        SectionTitle { text: qsTr("Windows keys"); visible: !menu.confirming }
                        Grid {
                            objectName: "streamKeysGrid"
                            visible: !menu.confirming
                            width: parent.width
                            columns: 2
                            spacing: 8
                            Repeater {
                                objectName: "streamKeysList"
                                model: menu.keyCombos
                                delegate: MenuButton {
                                    objectName: "streamKey_" + modelData.id
                                    width: (sections.width - 8) / 2
                                    text: modelData.label
                                    hint: modelData.keys
                                    Accessible.name: modelData.label + " (" + modelData.keys + ")"
                                    onClicked: menu.sendCombo(modelData)
                                }
                            }
                        }
                        BodyText {
                            width: parent.width
                            visible: !menu.confirming
                            color: brand.muted
                            text: menu.lastSent.length > 0 ? qsTr("Sent to the machine: %1").arg(menu.lastSent)
                                                           : qsTr("Sends the keys to the remote Windows, even when your computer would keep them.")
                        }

                        // ---- Screen ----
                        SectionTitle { text: qsTr("Screen"); visible: !menu.confirming }
                        Column {
                            width: parent.width
                            spacing: 8
                            visible: !menu.confirming
                            MenuButton {
                                objectName: "streamModeFullscreen"
                                width: parent.width
                                text: qsTr("Fullscreen")
                                hint: menu.exclusiveAvailable ? qsTr("Exclusive: hides this menu. Back with %1").arg(menu.comboPrefix + "X") : ""
                                selected: menu.windowMode === 0
                                onClicked: menu.session.setStreamWindowMode(0)
                            }
                            MenuButton {
                                objectName: "streamModeDesktop"
                                width: parent.width
                                visible: menu.exclusiveAvailable
                                text: qsTr("Borderless fullscreen window")
                                selected: menu.windowMode === 1
                                onClicked: menu.session.setStreamWindowMode(1)
                            }
                            MenuButton {
                                objectName: "streamModeWindowed"
                                width: parent.width
                                text: qsTr("Window")
                                selected: menu.windowMode === 2
                                onClicked: menu.session.setStreamWindowMode(2)
                            }
                        }

                        // ---- Mac keyboard ----
                        SectionTitle { text: qsTr("Mac keyboard"); visible: menu.macOS && !menu.confirming }
                        Switch {
                            objectName: "streamCmdAsCtrl"
                            width: parent.width
                            visible: menu.macOS && !menu.confirming
                            text: qsTr("Cmd works as Ctrl")
                            font.family: "Inter"
                            font.pointSize: menu.bodyPointSize
                            checked: !!menu.session && !!menu.session.cmdAsCtrl
                            onToggled: menu.session.setCmdAsCtrl(checked)
                        }
                        BodyText {
                            width: parent.width
                            visible: menu.macOS && !menu.confirming
                            color: brand.muted
                            text: qsTr("On: Cmd+C, Cmd+V, Cmd+Z… reach Windows as Ctrl. Off: Cmd is the Windows key. Option is always Alt.")
                        }

                        // ---- Session ----
                        SectionTitle { text: qsTr("Session"); visible: !menu.confirming }
                        Column {
                            width: parent.width
                            spacing: 8
                            visible: !menu.confirming
                            MenuButton {
                                objectName: "streamQuit"
                                width: parent.width
                                text: qsTr("Leave stream")
                                hint: qsTr("Disconnects; the machine stays on · %1").arg(menu.comboPrefix + "Q")
                                onClicked: menu.session.quitStream()
                            }
                            MenuButton {
                                objectName: "streamQuitApp"
                                width: parent.width
                                visible: !!menu.session && !!menu.session.quitAppAvailable
                                text: qsTr("Leave and quit the app on the remote PC")
                                hint: qsTr("Closes the streamed app; the machine stays on")
                                onClicked: menu.session.quitStreamAndApp()
                            }
                            MenuButton {
                                objectName: "streamMenuHide"
                                width: parent.width
                                text: qsTr("Hide this menu")
                                hint: qsTr("Show it again with %1 or in Settings").arg(menu.hideShortcutText)
                                onClicked: if (menu.session) menu.session.toggleStreamMenuHidden()
                            }
                        }

                        // ---- Shortcuts ----
                        SectionTitle { text: qsTr("Shortcuts"); visible: !menu.confirming }
                        Column {
                            objectName: "streamShortcuts"
                            width: parent.width
                            spacing: 4
                            visible: !menu.confirming
                            ShortcutRow { action: qsTr("Show/hide this menu"); keys: menu.hideShortcutText }
                            ShortcutRow { action: qsTr("Open/close the panel"); keys: menu.comboPrefix + "O" }
                            ShortcutRow { action: qsTr("Leave stream"); keys: menu.comboPrefix + "Q" }
                            ShortcutRow { action: qsTr("Fullscreen / window"); keys: menu.comboPrefix + "X" }
                            ShortcutRow { action: qsTr("Release mouse and keyboard"); keys: menu.comboPrefix + "Z" }
                            ShortcutRow { action: qsTr("Mouse mode"); keys: menu.comboPrefix + "M" }
                            ShortcutRow { action: qsTr("Type clipboard text"); keys: menu.comboPrefix + "V" }
                            ShortcutRow { action: qsTr("Statistics"); keys: menu.comboPrefix + "S" }
                            ShortcutRow { action: qsTr("Minimize"); keys: menu.comboPrefix + "D" }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: menu.confirming
                    MenuButton {
                        Layout.fillWidth: true
                        text: qsTr("Cancel")
                        onClicked: menu.controller.cancelDisconnect()
                    }
                    MenuButton {
                        objectName: "streamGuestConfirm"
                        Layout.fillWidth: true
                        enabled: menu.guestsAvailable && !menu.controller.busy
                        text: qsTr("Disconnect")
                        onClicked: menu.controller.confirmDisconnect()
                    }
                }
            }
        }
    }
}
