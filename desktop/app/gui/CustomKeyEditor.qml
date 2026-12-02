import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

// "Minhas teclas" editor: create, edit and delete user key combos.
// `store` is either the stream Session or StreamingPreferences (same API:
// customKeys, customKeyChoices(), validateCustomKey(), saveCustomKey(),
// removeCustomKey(), vkFromQtKey(), maxCustomKeys()).
Column {
    id: editor
    property var store
    property bool macOS: Qt.platform.os === "osx" || Qt.platform.os === "macos"
    property real bodyPointSize: Math.max(11, Qt.application.font.pointSize)
    property color foreground: "#f8f5ff"
    property color muted: "#9793aa"
    property color danger: "#f87171"
    readonly property var keys: store && store.customKeys ? store.customKeys : []
    readonly property int maxKeys: store ? store.maxCustomKeys() : 20
    // Editing state (-2 = closed, -1 = new key, >= 0 = editing that index)
    property int editIndex: -2
    property int modifiers: 0
    property int vk: 0
    property int error: 0
    property bool capturing: false
    readonly property var choices: {
        var list = [{vk: 0, name: qsTr("(no key)")}]
        return store ? list.concat(store.customKeyChoices()) : list
    }
    spacing: 8

    // Same bits as StreamKeys::Modifier.
    readonly property int modShift: 0x01
    readonly property int modCtrl: 0x02
    readonly property int modAlt: 0x04
    readonly property int modWin: 0x08

    function startEdit(index) {
        editIndex = index
        error = 0
        capturing = false
        if (index >= 0) {
            nameField.text = keys[index].name
            modifiers = keys[index].modifiers
            vk = keys[index].vk
        } else {
            nameField.text = ""
            modifiers = 0
            vk = 0
        }
    }
    function choiceIndex(code) {
        for (var i = 0; i < choices.length; i++) if (choices[i].vk === code) return i
        return 0
    }
    function previewText() {
        var parts = []
        if (modifiers & modCtrl) parts.push("Ctrl")
        if (modifiers & modAlt) parts.push("Alt")
        if (modifiers & modShift) parts.push("Shift")
        if (modifiers & modWin) parts.push("Win")
        if (vk) parts.push(choices[choiceIndex(vk)].name)
        return parts.join(" + ")
    }
    function save() {
        error = store.saveCustomKey(editIndex, nameField.text, modifiers, vk)
        if (error === 0) editIndex = -2
    }
    // Physical-key recording (keyboard shortcut capture). Returns true when a key was taken.
    function captureKey(key, keyModifiers) {
        if (key === Qt.Key_Escape && keyModifiers === Qt.NoModifier) { capturing = false; return false }
        var code = store.vkFromQtKey(key)
        if (code === 0) return false // still holding modifiers only
        var m = 0
        if (keyModifiers & Qt.ShiftModifier) m |= modShift
        if (keyModifiers & Qt.AltModifier) m |= modAlt
        // On macOS Qt reports Cmd as Control and the Control key as Meta: both become Ctrl.
        if (keyModifiers & Qt.ControlModifier) m |= modCtrl
        if (keyModifiers & Qt.MetaModifier) m |= macOS ? modCtrl : modWin
        modifiers = m
        vk = code
        capturing = false
        return true
    }
    function errorText(code) {
        if (code === 1) return qsTr("Pick a key (only Win can be used alone).")
        if (code === 2) return qsTr("You can save up to %1 keys.").arg(maxKeys)
        if (code === 3) return qsTr("This key cannot be sent.")
        return ""
    }

    component SmallText: Label {
        width: parent ? parent.width : implicitWidth
        font.family: "Inter"
        font.pointSize: editor.bodyPointSize
        color: editor.foreground
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }

    Repeater {
        objectName: "customKeysEditList"
        model: editor.keys
        delegate: RowLayout {
            width: editor.width
            Label {
                Layout.fillWidth: true
                text: modelData.name.length > 0 ? modelData.name + " · " + modelData.keys : modelData.keys
                font.family: "Inter"
                font.pointSize: editor.bodyPointSize
                color: editor.foreground
                elide: Text.ElideRight
            }
            Button {
                objectName: "customKeyEdit_" + index
                text: qsTr("Edit")
                onClicked: editor.startEdit(index)
            }
            Button {
                objectName: "customKeyRemove_" + index
                text: qsTr("Delete")
                onClicked: { editor.store.removeCustomKey(index); editor.editIndex = -2 }
            }
        }
    }
    Button {
        objectName: "customKeyAdd"
        visible: editor.editIndex === -2
        enabled: editor.keys.length < editor.maxKeys
        text: editor.keys.length < editor.maxKeys ? qsTr("Add key") : qsTr("Limit of %1 keys reached").arg(editor.maxKeys)
        onClicked: editor.startEdit(-1)
    }

    Column {
        objectName: "customKeyForm"
        width: parent.width
        spacing: 8
        visible: editor.editIndex !== -2
        TextField {
            id: nameField
            objectName: "customKeyName"
            width: parent.width
            maximumLength: 40
            placeholderText: qsTr("Name (optional)")
        }
        Flow {
            width: parent.width
            spacing: 6
            Repeater {
                model: [
                    {bit: editor.modWin, label: "Win"},
                    {bit: editor.modCtrl, label: "Ctrl"},
                    {bit: editor.modAlt, label: "Alt"},
                    {bit: editor.modShift, label: "Shift"}
                ]
                delegate: Button {
                    objectName: "customKeyMod_" + modelData.label
                    text: modelData.label
                    checkable: true
                    checked: (editor.modifiers & modelData.bit) !== 0
                    onClicked: editor.modifiers = checked ? (editor.modifiers | modelData.bit) : (editor.modifiers & ~modelData.bit)
                }
            }
        }
        ComboBox {
            objectName: "customKeyChoice"
            width: parent.width
            model: editor.choices
            textRole: "name"
            currentIndex: editor.choiceIndex(editor.vk)
            onActivated: function(i) { editor.vk = editor.choices[i].vk }
            Accessible.name: qsTr("Key")
        }
        Button {
            id: captureButton
            objectName: "customKeyCapture"
            width: parent.width
            text: editor.capturing ? qsTr("Press the keys now… (Esc cancels)") : qsTr("Record from keyboard")
            onClicked: { editor.capturing = true; captureButton.forceActiveFocus() }
            Keys.onPressed: function(event) {
                if (!editor.capturing) return
                event.accepted = true
                editor.captureKey(event.key, event.modifiers)
            }
        }
        SmallText {
            visible: editor.macOS
            color: editor.muted
            text: qsTr("On a Mac, Cmd and system shortcuts do not reach the recorder: click Win/Ctrl/Alt/Shift and pick the key in the list.")
        }
        SmallText {
            objectName: "customKeyPreview"
            text: editor.previewText().length > 0 ? editor.previewText() : qsTr("Nothing selected")
        }
        SmallText {
            objectName: "customKeyError"
            visible: text.length > 0
            color: editor.danger
            text: editor.errorText(editor.error)
        }
        RowLayout {
            width: parent.width
            Button {
                Layout.fillWidth: true
                objectName: "customKeyCancel"
                text: qsTr("Cancel")
                onClicked: { editor.editIndex = -2; editor.capturing = false }
            }
            Button {
                Layout.fillWidth: true
                objectName: "customKeySave"
                text: qsTr("Save")
                onClicked: editor.save()
            }
        }
    }
}
