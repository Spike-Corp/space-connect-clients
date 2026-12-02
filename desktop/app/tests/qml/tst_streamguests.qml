import QtQuick 2.15
import QtTest 1.2

TestCase {
    id: testCase
    name: "StreamGuestsMenu"
    when: windowShown
    width: 1000
    height: 700

    QtObject {
        id: guests
        property bool ownerSession: true
        property bool busy: false
        property bool loaded: true
        property var guests: [
            {userId: "friend", displayName: "Friend with a long account name", devices: [{platform: "android"}, {platform: "windows"}]}
        ]
        property int unidentifiedCount: 1
        property string errorMessage: ""
        property string notice: ""
        property var partialResult: ({})
        property string confirmationName: ""
        property int confirmed: 0
        function refresh() { busy = true }
        function requestDisconnect(id) { if (id === "friend") confirmationName = this.guests[0].displayName }
        function cancelDisconnect() { confirmationName = "" }
        function confirmDisconnect() { if (confirmationName) { confirmed++; confirmationName = ""; busy = true } }
    }
    QtObject {
        id: stream
        property var streamGuests: guests
        property rect streamMenuBounds: Qt.rect(100, 50, 900, 640)
        property bool streamMenuVisible: true
        property bool streamMenuOpen: false
        property bool streamGuestMenuHidden: false
        property var streamMenuParent: null
        property bool returnFocus: false
        property var streamKeyCombos: [
            {index: 0, id: "win", label: "Start menu", keys: "Win"},
            {index: 1, id: "win_d", label: "Show desktop", keys: "Win + D"},
            {index: 2, id: "ctrl_alt_del", label: "Security options", keys: "Ctrl + Alt + Del"}
        ]
        property int streamWindowMode: 1
        property bool exclusiveFullscreenAvailable: true
        property bool cmdAsCtrl: true
        property var sentCombos: []
        property var customKeys: []
        property var sentCustom: []
        property bool quitAppAvailable: true
        property int appQuits: 0
        function customKeyChoices() { return [{vk: 0x41, name: "A"}, {vk: 0x1B, name: "Esc"}, {vk: 0x70, name: "F1"}] }
        function maxCustomKeys() { return 2 }
        function vkFromQtKey(k) { return k === Qt.Key_A ? 0x41 : (k === Qt.Key_F1 ? 0x70 : 0) }
        function keysText(m, vk) {
            var p = []
            if (m & 2) p.push("Ctrl"); if (m & 4) p.push("Alt"); if (m & 1) p.push("Shift"); if (m & 8) p.push("Win")
            if (vk) p.push(vk === 0x41 ? "A" : vk === 0x1B ? "Esc" : "F1")
            return p.join(" + ")
        }
        function validateCustomKey(index, m, vk) {
            if (vk === 0 && m !== 8) return 1
            if ((index < 0 || index >= customKeys.length) && customKeys.length >= maxCustomKeys()) return 2
            return 0
        }
        function saveCustomKey(index, name, m, vk) {
            var e = validateCustomKey(index, m, vk)
            if (e) return e
            var list = customKeys.slice()
            var key = {name: name, modifiers: m, vk: vk, keys: keysText(m, vk), label: name.length ? name : keysText(m, vk)}
            if (index >= 0 && index < list.length) list[index] = key; else list.push(key)
            for (var i = 0; i < list.length; i++) list[i].index = i
            customKeys = list
            return 0
        }
        function removeCustomKey(index) {
            var list = customKeys.slice(); list.splice(index, 1)
            for (var i = 0; i < list.length; i++) list[i].index = i
            customKeys = list
        }
        function sendStreamCustomKey(index) { var s = sentCustom.slice(); s.push(index); sentCustom = s }
        function quitStreamAndApp() { appQuits++ }
        property int requestedMode: -1
        property int quits: 0
        signal streamMenuChanged()
        function sendStreamKeyCombo(index) { var s = sentCombos.slice(); s.push(index); sentCombos = s }
        function setStreamWindowMode(mode) { requestedMode = mode; streamWindowMode = mode }
        function setCmdAsCtrl(enabled) { cmdAsCtrl = enabled }
        function quitStream() { quits++ }
        function toggleStreamMenuHidden() { toggleStreamGuestMenuHidden() }
        function toggleStreamMenu() { streamMenuOpen = !streamMenuOpen; streamMenuChanged() }
        function closeStreamMenu(restore) { returnFocus = restore; streamMenuOpen = false; streamMenuChanged() }
        function setStreamMenuFocused(active) {}
        function toggleStreamGuestMenuHidden() { streamGuestMenuHidden = !streamGuestMenuHidden; streamMenuChanged() }
    }
    property var menuFactory
    function initTestCase() {
        menuFactory = Qt.createComponent(Qt.resolvedUrl("../../gui/StreamSideMenuWindow.qml"))
        tryCompare(menuFactory, "status", Component.Ready)
    }

    function keyButton(menu, id) {
        var list = findChild(menu, "streamKeysList")
        for (var i = 0; list && i < list.count; i++)
            if (list.itemAt(i).objectName === "streamKey_" + id) return list.itemAt(i)
        return null
    }

    function createMenu() {
        return createTemporaryObject(menuFactory, testCase, {session: stream, reducedMotion: true})
    }

    function init() {
        guests.ownerSession = true
        guests.busy = false
        guests.loaded = true
        guests.errorMessage = ""
        guests.notice = ""
        guests.confirmationName = ""
        guests.confirmed = 0
        guests.partialResult = ({})
        stream.streamMenuBounds = Qt.rect(100, 50, 900, 640)
        stream.streamMenuVisible = true
        stream.streamMenuOpen = false
        stream.streamGuestMenuHidden = false
        stream.returnFocus = false
        stream.sentCombos = []
        stream.requestedMode = -1
        stream.streamWindowMode = 1
        stream.exclusiveFullscreenAvailable = true
        stream.cmdAsCtrl = true
        stream.quits = 0
        stream.customKeys = []
        stream.sentCustom = []
        stream.quitAppAvailable = true
        stream.appQuits = 0
        stream.streamGuests = guests
    }

    function test_bubble_is_local_to_the_stream_and_has_a_real_touch_target() {
        var menu = createMenu()
        verify(menu)
        tryCompare(menu, "visible", true)
        compare(menu.width, 48)
        compare(menu.height, 48)
        verify(menu.x >= stream.streamMenuBounds.x)
        verify(menu.x + menu.width <= stream.streamMenuBounds.x + stream.streamMenuBounds.width)
        var bubble = findChild(menu, "streamMenuHandle")
        verify(bubble && bubble.width >= 48 && bubble.height >= 48)
        mouseClick(bubble)
        tryCompare(stream, "streamMenuOpen", true)
        verify(menu.width > 48)
        verify(findChild(menu, "streamMenuPanel").visible)
        var close = findChild(menu, "streamMenuClose")
        verify(close && close.width >= 48 && close.height >= 48)
        // Offscreen Qt test harness does not size the secondary Tool window's
        // contentItem, collapsing the panel layout so header/footer buttons
        // overlap; a coordinate-based mouseClick would be routed to an
        // overlapping footer button. Trigger the close action directly to
        // verify the close -> collapse behavior reliably.
        close.clicked()
        tryCompare(menu, "width", 48)
        compare(stream.returnFocus, true)
    }

    function test_friend_selection_requires_confirmation_and_does_not_block_close() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        verify(waitForRendering(menu.contentItem))
        var list = findChild(menu, "streamGuestsList")
        compare(list.count, 1)
        var friend = list.itemAt(0)
        verify(friend && friend.height >= 48 && friend.width > 0)
        friend.clicked()
        tryCompare(guests, "confirmationName", guests.guests[0].displayName)
        compare(guests.confirmed, 0)
        var confirm = findChild(menu, "streamGuestConfirm")
        verify(confirm && confirm.visible && confirm.height >= 48)
        mouseClick(confirm)
        compare(guests.confirmed, 1)
        verify(findChild(menu, "streamGuestsBusy").running)
        mouseClick(findChild(menu, "streamMenuClose"))
        compare(stream.streamMenuOpen, false)
    }

    function test_guests_errors_and_partial_counts_remain_visible() {
        stream.streamMenuOpen = true
        guests.errorMessage = "Could not complete the operation."
        guests.partialResult = ({requested: 1, alreadyDisconnected: 2, failed: 1, notAttempted: 3})
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        compare(findChild(menu, "streamGuestsError").text, guests.errorMessage)
        var partial = findChild(menu, "streamGuestsPartial")
        verify(partial.visible && partial.text.indexOf("1") >= 0 && partial.text.indexOf("2") >= 0 && partial.text.indexOf("3") >= 0)
        findChild(menu, "streamGuestsRefresh").clicked()
        verify(guests.busy)
    }

    function test_small_stream_scrolls_content_without_losing_close_or_confirm() {
        stream.streamMenuBounds = Qt.rect(0, 0, 480, 240)
        stream.streamMenuOpen = true
        guests.confirmationName = "Friend with a very long account name that must remain readable"
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        verify(menu.height <= 240)
        var close = findChild(menu, "streamMenuClose")
        var confirm = findChild(menu, "streamGuestConfirm")
        verify(close.height >= 48 && confirm.height >= 48)
        verify(close.mapToItem(menu.contentItem, 0, 0).y >= 0)
        verify(confirm.mapToItem(menu.contentItem, 0, confirm.height).y <= menu.height)
        mouseClick(confirm)
        compare(guests.confirmed, 1)
    }

    function test_guests_section_is_owner_only_but_menu_is_for_every_session() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        verify(findChild(menu, "streamGuestsSection").visible)
        // Guest (not the owner): the menu stays, only the guests section goes away.
        guests.ownerSession = false
        compare(menu.visible, true)
        tryCompare(findChild(menu, "streamGuestsSection"), "visible", false)
        verify(keyButton(menu, "win").visible)
        verify(findChild(menu, "streamQuit").visible)
        // Session without any guest controller (plain host / friend VM without account).
        stream.streamGuests = null
        compare(menu.visible, true)
        compare(findChild(menu, "streamGuestsSection").visible, false)
        compare(findChild(menu, "streamGuestsList").count, 0)
        guests.ownerSession = true
        stream.streamGuests = guests
        tryCompare(findChild(menu, "streamGuestsSection"), "visible", true)
    }

    function test_no_window_after_alt_tab_or_session_end() {
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        guests.ownerSession = false
        compare(menu.visible, true)
        guests.ownerSession = true
        stream.streamMenuVisible = false
        tryCompare(menu, "visible", false)
        stream.streamMenuBounds = Qt.rect(0, 0, 0, 0)
        stream.streamMenuVisible = true
        compare(menu.visible, false)
    }

    function test_user_hide_override_hides_bubble_even_when_allowed() {
        // Automatic allow logic is on (owner session, menu visible, big bounds)
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        var bubble = findChild(menu, "streamMenuHandle")
        verify(bubble)
        tryCompare(bubble, "visible", true)
        // User flips the hide override on (the persisted preference / hotkey)
        stream.streamGuestMenuHidden = true
        tryCompare(menu, "visible", false)
        // Turning it back off restores the automatic behavior
        stream.streamGuestMenuHidden = false
        tryCompare(menu, "visible", true)
        tryCompare(findChild(menu, "streamMenuHandle"), "visible", true)
    }

    function test_user_hide_override_hides_open_panel() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        verify(findChild(menu, "streamMenuPanel").visible)
        stream.streamGuestMenuHidden = true
        tryCompare(menu, "visible", false)
    }

    function test_windows_keys_are_data_driven_and_close_the_panel() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        compare(findChild(menu, "streamKeysList").count, stream.streamKeyCombos.length)
        var cad = keyButton(menu, "ctrl_alt_del")
        verify(cad && cad.height >= 48)
        compare(cad.hint, "Ctrl + Alt + Del")
        cad.clicked()
        compare(stream.sentCombos, [2])
        compare(stream.streamMenuOpen, false)
        compare(stream.returnFocus, true)
    }

    function test_screen_modes_follow_the_session_and_hide_exclusive_without_it() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        verify(findChild(menu, "streamModeDesktop").selected)
        findChild(menu, "streamModeWindowed").clicked()
        compare(stream.requestedMode, 2)
        verify(findChild(menu, "streamModeWindowed").selected)
        verify(!findChild(menu, "streamModeDesktop").selected)
        findChild(menu, "streamModeFullscreen").clicked()
        compare(stream.requestedMode, 0)
        // macOS: no exclusive fullscreen, so only "Fullscreen" and "Window".
        stream.exclusiveFullscreenAvailable = false
        compare(findChild(menu, "streamModeDesktop").visible, false)
        verify(findChild(menu, "streamModeFullscreen").visible)
    }

    function test_mac_cmd_toggle_and_shortcuts() {
        stream.streamMenuOpen = true
        var menu = createTemporaryObject(menuFactory, testCase, {session: stream, reducedMotion: true, macOS: true})
        tryCompare(menu, "visible", true)
        var toggle = findChild(menu, "streamCmdAsCtrl")
        verify(toggle.visible)
        verify(toggle.checked)
        toggle.toggle()
        toggle.toggled()
        compare(stream.cmdAsCtrl, false)
        compare(menu.hideShortcutText, "Cmd+Shift+M")
        compare(menu.comboPrefix, "Ctrl+Option+Shift+")
        var pc = createTemporaryObject(menuFactory, testCase, {session: stream, reducedMotion: true, macOS: false})
        compare(findChild(pc, "streamCmdAsCtrl").visible, false)
        compare(pc.hideShortcutText, "Ctrl+Alt+Shift+H")
    }

    function test_session_section_quits_and_hides_the_whole_menu() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        findChild(menu, "streamQuit").clicked()
        compare(stream.quits, 1)
        findChild(menu, "streamMenuHide").clicked()
        tryCompare(menu, "visible", false)
        compare(stream.streamGuestMenuHidden, true)
    }

    function test_my_keys_create_edit_send_and_delete() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        var toggle = findChild(menu, "customKeysEditToggle")
        verify(toggle.visible)
        toggle.clicked()
        var editor = findChild(menu, "customKeysEditorLoader").item
        verify(editor)
        // Opens straight into "new key" when there are none.
        compare(editor.editIndex, -1)
        // Modifiers only: rejected.
        findChild(editor, "customKeyName").text = "Salvar tudo"
        editor.modifiers = editor.modCtrl | editor.modShift
        findChild(editor, "customKeySave").clicked()
        compare(editor.error, 1)
        verify(findChild(editor, "customKeyError").visible)
        compare(stream.customKeys.length, 0)
        // Pick a key from the list.
        editor.vk = 0x41
        compare(findChild(editor, "customKeyPreview").text, "Ctrl + Shift + A")
        findChild(editor, "customKeySave").clicked()
        compare(editor.error, 0)
        compare(stream.customKeys.length, 1)
        compare(editor.editIndex, -2)
        // Win alone is allowed.
        editor.startEdit(-1)
        editor.modifiers = editor.modWin
        editor.vk = 0
        findChild(editor, "customKeySave").clicked()
        compare(stream.customKeys.length, 2)
        // Limit (mock = 2).
        verify(!findChild(editor, "customKeyAdd").enabled)
        editor.startEdit(-1)
        editor.vk = 0x70
        findChild(editor, "customKeySave").clicked()
        compare(editor.error, 2)
        editor.editIndex = -2
        // Edit the first one.
        editor.startEdit(0)
        compare(findChild(editor, "customKeyName").text, "Salvar tudo")
        compare(editor.modifiers, editor.modCtrl | editor.modShift)
        editor.vk = 0x1B
        findChild(editor, "customKeySave").clicked()
        compare(stream.customKeys[0].keys, "Ctrl + Shift + Esc")
        // Buttons in "My keys" send through the session and close the panel.
        var list = findChild(menu, "customKeysList")
        compare(list.count, 2)
        compare(list.itemAt(0).text, "Salvar tudo")
        list.itemAt(1).clicked()
        compare(stream.sentCustom, [1])
        compare(stream.streamMenuOpen, false)
        // Delete.
        stream.streamMenuOpen = true
        editor.store.removeCustomKey(0)
        compare(stream.customKeys.length, 1)
        compare(findChild(menu, "customKeysList").count, 1)
    }

    function test_custom_key_capture_from_physical_keyboard() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        findChild(menu, "customKeysEditToggle").clicked()
        var editor = findChild(menu, "customKeysEditorLoader").item
        editor.macOS = false
        editor.capturing = true
        verify(!editor.captureKey(Qt.Key_Control, Qt.ControlModifier))
        compare(editor.capturing, true)
        verify(editor.captureKey(Qt.Key_F1, Qt.ControlModifier | Qt.MetaModifier))
        compare(editor.vk, 0x70)
        compare(editor.modifiers, editor.modCtrl | editor.modWin)
        compare(editor.capturing, false)
        // macOS: Cmd (Control) and Control (Meta) both mean Ctrl.
        editor.macOS = true
        verify(editor.captureKey(Qt.Key_A, Qt.MetaModifier | Qt.ShiftModifier))
        compare(editor.modifiers, editor.modCtrl | editor.modShift)
        compare(editor.vk, 0x41)
    }

    function test_quit_app_only_when_available() {
        stream.streamMenuOpen = true
        var menu = createMenu()
        tryCompare(menu, "visible", true)
        var quitApp = findChild(menu, "streamQuitApp")
        verify(quitApp.visible)
        quitApp.clicked()
        compare(stream.appQuits, 1)
        stream.quitAppAvailable = false
        compare(quitApp.visible, false)
    }
}
