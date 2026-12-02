import QtQuick 2.9
import QtQuick.Controls 2.3
import QtQuick.Layouts 1.2
import QtQuick.Window 2.2
import Qt.labs.settings 1.0

import StreamingPreferences 1.0
import ComputerManager 1.0
import SdlGamepadKeyNavigation 1.0
import SystemProperties 1.0
import LauncherApi 1.0
import MicLevelTester 1.0

Flickable {
    // Nível atual do mic (0.0-1.0) — atualizado pelo sinal do MicLevelTester
    property real micLevelValue: 0.0
    // Estado "testando" alimentado pelo sinal testingChanged — binding direto em
    // MicLevelTester.isTesting() não reavalia (método C++ sem NOTIFY), então a
    // barra e o texto do botão nunca mudavam (bug "testar microfone não faz nada").
    property bool micTesting: false

    Connections {
        target: MicLevelTester
        function onLevelChanged(level) {
            micLevelValue = level
        }
        function onTestingChanged() {
            micTesting = MicLevelTester.isTesting()
            if (!micTesting) micLevelValue = 0.0
        }
    }

    // Para de capturar ao sair das configurações (não vaza o microfone aberto).
    // O stop no Component.onDestruction fica no handler que já existe abaixo
    // (QML não aceita dois Component.onDestruction — quebrava o build Qt5).
    StackView.onDeactivated: {
        console.log("[MicTest] SettingsView deactivated — parando teste")
        MicLevelTester.stopTesting()
    }

    id: settingsPage
    objectName: qsTr("Settings")

    Settings {
        id: accessibilitySettings
        category: "accessibility"
        property bool reduceMotion: false
    }

    signal languageChanged()

    boundsBehavior: Flickable.OvershootBounds

    contentWidth: settingsColumn1.width > settingsColumn2.width ? settingsColumn1.width : settingsColumn2.width
    contentHeight: settingsColumn1.height > settingsColumn2.height ? settingsColumn1.height : settingsColumn2.height

    ScrollBar.vertical: ScrollBar {
        anchors {
            left: parent.right
            leftMargin: -10
        }
    }

    function isChildOfFlickable(item) {
        while (item) {
            if (item.parent === contentItem) {
                return true
            }

            item = item.parent
        }
        return false
    }

    NumberAnimation on contentY {
        id: autoScrollAnimation
        duration: 100
    }

    Window.onActiveFocusItemChanged: {
        var item = Window.activeFocusItem
        if (item) {
            // Ignore non-child elements like the toolbar buttons
            if (!isChildOfFlickable(item)) {
                return
            }

            // Map the focus item's position into our content item's coordinate space
            var pos = item.mapToItem(contentItem, 0, 0)

            // Ensure some extra space is visible around the element we're scrolling to
            var scrollMargin = height > 100 ? 50 : 0

            if (pos.y - scrollMargin < contentY) {
                autoScrollAnimation.from = contentY
                autoScrollAnimation.to = Math.max(pos.y - scrollMargin, 0)
                autoScrollAnimation.start()
            }
            else if (pos.y + item.height + scrollMargin > contentY + height) {
                autoScrollAnimation.from = contentY
                autoScrollAnimation.to = Math.min(pos.y + item.height + scrollMargin - height, contentHeight - height)
                autoScrollAnimation.start()
            }
        }
    }

    StackView.onActivated: {
        // This enables Tab and BackTab based navigation rather than arrow keys.
        // It is required to shift focus between controls on the settings page.
        SdlGamepadKeyNavigation.setUiNavMode(true)

        // Highlight the first item if a gamepad is connected
        if (SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
            resolutionComboBox.forceActiveFocus(Qt.TabFocus)
        }
    }

    StackView.onDeactivating: {
        SdlGamepadKeyNavigation.setUiNavMode(false)

        // Save the prefs so the Session can observe the changes
        StreamingPreferences.save()
    }

    Component.onDestruction: {
        // Also save preferences on destruction, since we won't get a
        // deactivating callback if the user just closes Moonlight
        StreamingPreferences.save()
        // Para o teste de mic se o app fechar com ele rodando
        MicLevelTester.stopTesting()
    }

    Column {
        padding: 10
        id: settingsColumn1
        width: settingsPage.width / 2
        spacing: 15

        GroupBox {
            id: basicSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/gauge.svg"; text: qsTr("Basic Settings"); accentColor: "#a482fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                Row {
                    width: parent.width
                    spacing: 6

                    Image {
                        source: "qrc:/res/icons/device-desktop.svg"
                        width: 16
                        height: 16
                        sourceSize: Qt.size(16, 16)
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Label {
                        id: resFPStitle
                        text: qsTr("Resolution and FPS")
                        font.pointSize: 12
                        wrapMode: Text.Wrap
                    }
                }

                Label {
                    width: parent.width
                    id: resFPSdesc
                    text: qsTr("Setting values too high for your PC or network connection may cause lag, stuttering, or errors.")
                    font.pointSize: 9
                    wrapMode: Text.Wrap
                }

                Row {
                    spacing: 5
                    width: parent.width

                    SpaceComboBox {
                        property int lastIndexValue

                        function addDetectedResolution(friendlyNamePrefix, rect) {
                            var indexToAdd = 0
                            for (var j = 0; j < resolutionComboBox.count; j++) {
                                var existing_width = parseInt(resolutionListModel.get(j).video_width);
                                var existing_height = parseInt(resolutionListModel.get(j).video_height);

                                if (rect.width === existing_width && rect.height === existing_height) {
                                    // Duplicate entry, skip
                                    indexToAdd = -1
                                    break
                                }
                                else if (rect.width * rect.height > existing_width * existing_height) {
                                    // Candidate entrypoint after this entry
                                    indexToAdd = j + 1
                                }
                            }

                            // Insert this display's resolution if it's not a duplicate
                            if (indexToAdd >= 0) {
                                resolutionListModel.insert(indexToAdd,
                                                           {
                                                               "text": friendlyNamePrefix+" ("+rect.width+"x"+rect.height+")",
                                                               "video_width": ""+rect.width,
                                                               "video_height": ""+rect.height,
                                                               "is_custom": false
                                                           })
                            }
                        }

                        // ignore setting the index at first, and actually set it when the component is loaded
                        Component.onCompleted: {
                            // Refresh display data before using it to build the list
                            SystemProperties.refreshDisplays()

                            // Add native and safe area resolutions for all attached displays
                            var done = false
                            for (var displayIndex = 0; !done; displayIndex++) {
                                var screenRect = SystemProperties.getNativeResolution(displayIndex);
                                var safeAreaRect = SystemProperties.getSafeAreaResolution(displayIndex);

                                if (screenRect.width === 0) {
                                    // Exceeded max count of displays
                                    done = true
                                    break
                                }

                                addDetectedResolution(qsTr("Native"), screenRect)
                                addDetectedResolution(qsTr("Native (Excluding Notch)"), safeAreaRect)
                            }

                            // Prune resolutions that are over the decoder's maximum
                            var max_pixels = SystemProperties.maximumResolution.width * SystemProperties.maximumResolution.height;
                            if (max_pixels > 0) {
                                for (var j = 0; j < resolutionComboBox.count; j++) {
                                    var existing_width = parseInt(resolutionListModel.get(j).video_width);
                                    var existing_height = parseInt(resolutionListModel.get(j).video_height);

                                    if (existing_width * existing_height > max_pixels) {
                                        resolutionListModel.remove(j)
                                        j--
                                    }
                                }
                            }

                            // load the saved width/height, and iterate through the ComboBox until a match is found
                            // and set it to that index.
                            var saved_width = StreamingPreferences.width
                            var saved_height = StreamingPreferences.height
                            var index_set = false
                            for (var i = 0; i < resolutionListModel.count; i++) {
                                var el_width = parseInt(resolutionListModel.get(i).video_width);
                                var el_height = parseInt(resolutionListModel.get(i).video_height);

                                if (saved_width === el_width && saved_height === el_height) {
                                    currentIndex = i
                                    index_set = true
                                    break
                                }
                            }

                            if (!index_set) {
                                // We did not find a match. This must be a custom resolution.
                                resolutionListModel.append({
                                                               "text": qsTr("Custom")+" ("+StreamingPreferences.width+"x"+StreamingPreferences.height+")",
                                                               "video_width": ""+StreamingPreferences.width,
                                                               "video_height": ""+StreamingPreferences.height,
                                                               "is_custom": true
                                                           })
                                currentIndex = resolutionListModel.count - 1
                            }
                            else {
                                resolutionListModel.append({
                                                               "text": qsTr("Custom"),
                                                               "video_width": "",
                                                               "video_height": "",
                                                               "is_custom": true
                                                           })
                            }

                            // Since we don't call activate() here, we need to trigger
                            // width calculation manually
                            recalculateWidth()

                            lastIndexValue = currentIndex
                        }

                        id: resolutionComboBox
                        maximumWidth: parent.width / 2
                        textRole: "text"
                        model: ListModel {
                            id: resolutionListModel
                            // Other elements may be added at runtime
                            // based on attached display resolution
                            ListElement {
                                text: qsTr("720p")
                                video_width: "1280"
                                video_height: "720"
                                is_custom: false
                            }
                            ListElement {
                                text: qsTr("1080p")
                                video_width: "1920"
                                video_height: "1080"
                                is_custom: false
                            }
                            ListElement {
                                text: qsTr("1440p")
                                video_width: "2560"
                                video_height: "1440"
                                is_custom: false
                            }
                            ListElement {
                                text: qsTr("4K")
                                video_width: "3840"
                                video_height: "2160"
                                is_custom: false
                            }
                        }

                        function updateBitrateForSelection() {
                            var selectedWidth = parseInt(resolutionListModel.get(currentIndex).video_width)
                            var selectedHeight = parseInt(resolutionListModel.get(currentIndex).video_height)

                            // Only modify the bitrate if the values actually changed
                            if (StreamingPreferences.width !== selectedWidth || StreamingPreferences.height !== selectedHeight) {
                                StreamingPreferences.width = selectedWidth
                                StreamingPreferences.height = selectedHeight

                                StreamingPreferences.bitrateKbps = StreamingPreferences.getDefaultBitrate(StreamingPreferences.width,
                                                                                                          StreamingPreferences.height,
                                                                                                          StreamingPreferences.fps,
                                                                                                          StreamingPreferences.enableYUV444);
                                bitrateSpinBox.syncFromPreferences()
                            }

                            lastIndexValue = currentIndex
                        }

                        // ::onActivated must be used, as it only listens for when the index is changed by a human
                        onActivated : {
                            if (resolutionListModel.get(currentIndex).is_custom) {
                                customResolutionDialog.open()
                            }
                            else {
                                updateBitrateForSelection()
                            }
                        }

                        NavigableDialog {
                            id: customResolutionDialog
                            standardButtons: Dialog.Ok | Dialog.Cancel
                            onOpened: {
                                // Force keyboard focus on the textbox so keyboard navigation works
                                widthField.forceActiveFocus()

                                // standardButton() was added in Qt 5.10, so we must check for it first
                                if (customResolutionDialog.standardButton) {
                                    customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                                }
                            }

                            onClosed: {
                                widthField.clear()
                                heightField.clear()
                            }

                            onRejected: {
                                resolutionComboBox.currentIndex = resolutionComboBox.lastIndexValue
                            }

                            function isInputValid() {
                                // If we have text in either textbox that isn't valid,
                                // reject the input.
                                if ((!widthField.acceptableInput && widthField.text) ||
                                        (!heightField.acceptableInput && heightField.text)) {
                                    return false
                                }

                                // The textboxes need to have text or placeholder text
                                if ((!widthField.text && !widthField.placeholderText) ||
                                        (!heightField.text && !heightField.placeholderText)) {
                                    return false
                                }

                                return true
                            }

                            onAccepted: {
                                // Reject if there's invalid input
                                if (!isInputValid()) {
                                    reject()
                                    return
                                }

                                var width = widthField.text ? widthField.text : widthField.placeholderText
                                var height = heightField.text ? heightField.text : heightField.placeholderText

                                // Find and update the custom entry
                                for (var i = 0; i < resolutionListModel.count; i++) {
                                    if (resolutionListModel.get(i).is_custom) {
                                        resolutionListModel.setProperty(i, "video_width", width)
                                        resolutionListModel.setProperty(i, "video_height", height)
                                        resolutionListModel.setProperty(i, "text", "Custom ("+width+"x"+height+")")

                                        // Now update the bitrate using the custom resolution
                                        resolutionComboBox.currentIndex = i
                                        resolutionComboBox.updateBitrateForSelection()

                                        // Update the combobox width too
                                        resolutionComboBox.recalculateWidth()
                                        break
                                    }
                                }
                            }

                            ColumnLayout {
                                Label {
                                    text: qsTr("Custom resolutions are not officially supported by GameStream, so it will not set your host display resolution. You will need to set it manually while in game.") + "\n\n" +
                                          qsTr("Resolutions that are not supported by your client or host PC may cause streaming errors.") + "\n"
                                    wrapMode: Label.WordWrap
                                    Layout.maximumWidth: 300
                                }

                                Label {
                                    text: qsTr("Enter a custom resolution:")
                                    font.bold: true
                                }

                                RowLayout {
                                    TextField {
                                        id: widthField
                                        maximumLength: 5
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        placeholderText: resolutionListModel.get(resolutionComboBox.currentIndex).video_width
                                        validator: IntValidator{bottom:256; top:8192}
                                        focus: true

                                        onTextChanged: {
                                            // standardButton() was added in Qt 5.10, so we must check for it first
                                            if (customResolutionDialog.standardButton) {
                                                customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                                            }
                                        }

                                        Keys.onReturnPressed: {
                                            customResolutionDialog.accept()
                                        }

                                        Keys.onEnterPressed: {
                                            customResolutionDialog.accept()
                                        }
                                    }

                                    Label {
                                        text: "x"
                                        font.bold: true
                                    }

                                    TextField {
                                        id: heightField
                                        maximumLength: 5
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        placeholderText: resolutionListModel.get(resolutionComboBox.currentIndex).video_height
                                        validator: IntValidator{bottom:256; top:8192}

                                        onTextChanged: {
                                            // standardButton() was added in Qt 5.10, so we must check for it first
                                            if (customResolutionDialog.standardButton) {
                                                customResolutionDialog.standardButton(Dialog.Ok).enabled = customResolutionDialog.isInputValid()
                                            }
                                        }

                                        Keys.onReturnPressed: {
                                            customResolutionDialog.accept()
                                        }

                                        Keys.onEnterPressed: {
                                            customResolutionDialog.accept()
                                        }
                                    }
                                }
                            }
                        }
                    }

                    SpaceComboBox {
                        property int lastIndexValue

                        function updateBitrateForSelection() {
                            // Only modify the bitrate if the values actually changed
                            var selectedFps = parseInt(model.get(fpsComboBox.currentIndex).video_fps)
                            if (StreamingPreferences.fps !== selectedFps) {
                                StreamingPreferences.fps = selectedFps

                                StreamingPreferences.bitrateKbps = StreamingPreferences.getDefaultBitrate(StreamingPreferences.width,
                                                                                                          StreamingPreferences.height,
                                                                                                          StreamingPreferences.fps,
                                                                                                          StreamingPreferences.enableYUV444);
                                bitrateSpinBox.syncFromPreferences()
                            }

                            lastIndexValue = currentIndex
                        }

                        NavigableDialog {
                            function isInputValid() {
                                // If we have text that isn't valid, reject the input.
                                if (!fpsField.acceptableInput && fpsField.text) {
                                    return false
                                }

                                // The textbox needs to have text or placeholder text
                                if (!fpsField.text && !fpsField.placeholderText) {
                                    return false
                                }

                                return true
                            }

                            id: customFpsDialog
                            standardButtons: Dialog.Ok | Dialog.Cancel
                            onOpened: {
                                // Force keyboard focus on the textbox so keyboard navigation works
                                fpsField.forceActiveFocus()

                                // standardButton() was added in Qt 5.10, so we must check for it first
                                if (customFpsDialog.standardButton) {
                                    customFpsDialog.standardButton(Dialog.Ok).enabled = customFpsDialog.isInputValid()
                                }
                            }

                            onClosed: {
                                fpsField.clear()
                            }

                            onRejected: {
                                fpsComboBox.currentIndex = fpsComboBox.lastIndexValue
                            }

                            onAccepted: {
                                // Reject if there's invalid input
                                if (!isInputValid()) {
                                    reject()
                                    return
                                }

                                var fps = fpsField.text ? fpsField.text : fpsField.placeholderText

                                // Find and update the custom entry
                                for (var i = 0; i < fpsListModel.count; i++) {
                                    if (fpsListModel.get(i).is_custom) {
                                        fpsListModel.setProperty(i, "video_fps", fps)
                                        fpsListModel.setProperty(i, "text", qsTr("Custom (%1 FPS)").arg(fps))

                                        // Now update the bitrate using the custom resolution
                                        fpsComboBox.currentIndex = i
                                        fpsComboBox.updateBitrateForSelection()

                                        // Update the combobox width too
                                        fpsComboBox.recalculateWidth()
                                        break
                                    }
                                }
                            }

                            ColumnLayout {
                                Label {
                                    text: qsTr("Enter a custom frame rate:")
                                    font.bold: true
                                }

                                RowLayout {
                                    TextField {
                                        id: fpsField
                                        maximumLength: 4
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        placeholderText: fpsListModel.get(fpsComboBox.currentIndex).video_fps
                                        validator: IntValidator{bottom:10; top:9999}
                                        focus: true

                                        onTextChanged: {
                                            // standardButton() was added in Qt 5.10, so we must check for it first
                                            if (customFpsDialog.standardButton) {
                                                customFpsDialog.standardButton(Dialog.Ok).enabled = customFpsDialog.isInputValid()
                                            }
                                        }

                                        Keys.onReturnPressed: {
                                            customFpsDialog.accept()
                                        }

                                        Keys.onEnterPressed: {
                                            customFpsDialog.accept()
                                        }
                                    }
                                }
                            }
                        }

                        function addRefreshRateOrdered(fpsListModel, refreshRate, description, custom) {
                            var indexToAdd = 0
                            for (var j = 0; j < fpsListModel.count; j++) {
                                var existing_fps = parseInt(fpsListModel.get(j).video_fps);

                                if (refreshRate === existing_fps || (custom && fpsListModel.get(j).is_custom)) {
                                    // Duplicate entry, skip
                                    indexToAdd = -1
                                    break
                                }
                                else if (refreshRate > existing_fps) {
                                    // Candidate entrypoint after this entry
                                    indexToAdd = j + 1
                                }
                            }

                            // Insert this frame rate if it's not a duplicate
                            if (indexToAdd >= 0) {
                                // Custom values always go at the end of the list
                                if (custom) {
                                    indexToAdd = fpsListModel.count
                                }

                                fpsListModel.insert(indexToAdd,
                                                    {
                                                        "text": description,
                                                        "video_fps": ""+refreshRate,
                                                        "is_custom": custom
                                                    })
                            }

                            return indexToAdd
                        }

                        function reinitialize() {
                            // Add native refresh rate for all attached displays
                            var done = false
                            for (var displayIndex = 0; !done; displayIndex++) {
                                var refreshRate = SystemProperties.getRefreshRate(displayIndex);
                                if (refreshRate === 0) {
                                    // Exceeded max count of displays
                                    done = true
                                    break
                                }

                                addRefreshRateOrdered(fpsListModel, refreshRate, qsTr("%1 FPS").arg(refreshRate), false)
                            }

                            var saved_fps = StreamingPreferences.fps
                            var found = false
                            for (var i = 0; i < model.count; i++) {
                                var el_fps = parseInt(model.get(i).video_fps);

                                // Look for a matching frame rate
                                if (saved_fps === el_fps) {
                                    currentIndex = i
                                    found = true
                                    break
                                }
                            }

                            // If we didn't find one, add a custom frame rate for the current value
                            if (!found) {
                                currentIndex = addRefreshRateOrdered(model, saved_fps, qsTr("Custom (%1 FPS)").arg(saved_fps), true)
                            }
                            else {
                                addRefreshRateOrdered(model, "", qsTr("Custom"), true)
                            }

                            recalculateWidth()

                            lastIndexValue = currentIndex
                        }

                        // ignore setting the index at first, and actually set it when the component is loaded
                        Component.onCompleted: {
                            reinitialize()
                            languageChanged.connect(reinitialize)
                        }

                        model: ListModel {
                            id: fpsListModel
                            // Other elements may be added at runtime
                            ListElement {
                                text: qsTr("30 FPS")
                                video_fps: "30"
                                is_custom: false
                            }
                            ListElement {
                                text: qsTr("60 FPS")
                                video_fps: "60"
                                is_custom: false
                            }
                        }

                        id: fpsComboBox
                        maximumWidth: parent.width / 2
                        textRole: "text"
                        // ::onActivated must be used, as it only listens for when the index is changed by a human
                        onActivated : {
                            if (model.get(currentIndex).is_custom) {
                                customFpsDialog.open()
                            }
                            else {
                                updateBitrateForSelection()
                            }
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: 6

                    Image {
                        source: "qrc:/res/icons/gauge.svg"
                        width: 16
                        height: 16
                        sourceSize: Qt.size(16, 16)
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Label {
                        id: bitrateTitle
                        text: qsTr("Video bitrate")
                        font.pointSize: 12
                        wrapMode: Text.Wrap
                    }
                }

                Label {
                    width: parent.width
                    id: bitrateDesc
                    text: qsTr("Lower the bitrate on slower connections. Raise the bitrate to increase image quality.")
                    font.pointSize: 9
                    wrapMode: Text.Wrap
                }

                Label {
                    width: parent.width
                    text: qsTr("Tipo de plano")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                SpaceComboBox {
                    id: bitrateProfileComboBox
                    hoverEnabled: true
                    textRole: "text"

                    // A posição é o perfil do LauncherApi: 0 = automático, 1 = host dedicado, 2 = cloud.
                    model: ListModel {
                        ListElement { text: qsTr("Automático (detectar pelo plano da VM)") }
                        ListElement { text: qsTr("Host dedicado (até 100 Mbps)") }
                        ListElement { text: qsTr("Cloud (até 25 Mbps)") }
                    }

                    Component.onCompleted: currentIndex = LauncherApi.bitrateProfile()

                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated: {
                        // activated também dispara ao reescolher o mesmo item: não zera o bitrate à toa.
                        if (LauncherApi.bitrateProfile() === currentIndex)
                            return
                        LauncherApi.setBitrateProfile(currentIndex)
                        bitrateSpinBox.applyProfile()
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Automático reconhece se a sua VM é host dedicado ou cloud e libera o limite certo. Escolha à mão só se o app não conseguir detectar.")
                }

                Label {
                    width: parent.width
                    id: bitrateTierDesc
                    font.pointSize: 9
                    font.italic: true
                    wrapMode: Text.Wrap
                }

                SpaceSpinBox {
                    id: bitrateSpinBox
                    from: 1
                    stepSize: 1
                    editable: true

                    property int maxMbps: 25
                    to: maxMbps

                    // True only when "maxMbps" reflects a ceiling actually confirmed by the
                    // launcher/backend for this host (launcherMaxKbps > 0). False means "to" is
                    // just the local GPU-string fallback used while we're still waiting for that
                    // confirmation - see updateMaxBitrate()/syncFromPreferences() below.
                    property bool maxMbpsConfirmed: false

                    // Guards against re-entrant writes while syncFromPreferences() is
                    // itself assigning "value" below.
                    property bool syncingFromPreferences: false

                    // True while updateMaxBitrate() is changing "to", which can trigger the
                    // spin box's own internal clamp of "value" (firing onValueChanged) before
                    // syncFromPreferences() ever runs. Lets onValueChanged tell that automatic
                    // clamp apart from the user directly editing the control.
                    property bool updatingMaxBitrate: false

                    // False until Component.onCompleted has run the initial updateMaxBitrate()/
                    // syncFromPreferences() pair. A stock Qt SpinBox coerces its default value
                    // (0) up to "from" (1 Mbps) while the control is still being constructed -
                    // i.e. before that initial sync - and that coercion fires onValueChanged.
                    // Without this guard the coercion persisted a bogus 1 Mbps to
                    // StreamingPreferences.bitrateKbps, clobbering the real saved value every
                    // single time the Settings page was opened: the user could raise the bitrate
                    // but it snapped back to 1 Mbps on reopen. onValueChanged must not persist
                    // anything until the real value has actually been loaded.
                    property bool preferencesLoaded: false

                    textFromValue: function(value, locale) { return value + " Mbps" }
                    valueFromText: function(text, locale) { return parseInt(text) || 0 }

                    // Matches GPU model strings reported by the host's /serverinfo (e.g. "NVIDIA L4",
                    // "NVIDIA GeForce RTX 3080 Ti", "NVIDIA A10-4Q") against Space Cloud's dedicated
                    // "physical machine" tier hardware. Word boundaries (\b) keep this from false-
                    // matching similarly-named but different GPUs, e.g. "A10" must not match "A100",
                    // and "L4" must not match "L40"/"L40S".
                    function isHighTierGpu(gpuModel) {
                        return !!gpuModel && /\b(L4|A10|RTX 3080 Ti)\b/i.test(gpuModel)
                    }

                    function updateMaxBitrate() {
                        // O teto vem do LauncherApi: tipo da VM em uso (host dedicado = 100 Mbps,
                        // cloud = 25 Mbps) detectado pelo backend, ou o perfil escolhido no
                        // seletor "Tipo de plano". Só cai na heurística local de GPU quando
                        // nada disso está disponível (backend antigo ou nenhuma conexão ainda).
                        var launcherMaxKbps = LauncherApi.maxBitrateKbps()
                        updatingMaxBitrate = true
                        if (launcherMaxKbps > 0) {
                            maxMbps = Math.round(launcherMaxKbps / 1000)
                            maxMbpsConfirmed = true
                        } else {
                            maxMbps = isHighTierGpu(ComputerManager.getPrimaryGpuModel()) ? 50 : 25
                            maxMbpsConfirmed = false
                        }
                        updatingMaxBitrate = false
                        bitrateTierDesc.text = describeBitrateTier()
                    }

                    function tierLabel(tier) {
                        if (tier === "physical") return qsTr("host dedicado")
                        if (tier === "cloud") return qsTr("cloud")
                        return ""
                    }

                    // Texto abaixo do seletor: o que o app detectou e qual teto está valendo.
                    function describeBitrateTier() {
                        var profile = LauncherApi.bitrateProfile()
                        var info = LauncherApi.bitrateInfo()
                        var fromBackend = info.detectedSource === "machine" || info.detectedSource === "machines"

                        if (profile === 1 || profile === 2) {
                            var manual = qsTr("Escolhido manualmente: %1 — limite de %2 Mbps.")
                                .arg(tierLabel(profile === 1 ? "physical" : "cloud")).arg(maxMbps)
                            if (profile === 1 && fromBackend && info.detectedTier === "cloud")
                                manual += " " + qsTr("A sua VM foi identificada como cloud, então o limite não passa disso.")
                            return manual
                        }

                        if (fromBackend && tierLabel(info.detectedTier) !== "") {
                            if (info.machineName !== "")
                                return qsTr("Detectado: %1 (%2) — limite de %3 Mbps.")
                                    .arg(tierLabel(info.detectedTier)).arg(info.machineName).arg(maxMbps)
                            return qsTr("Detectado: %1 (todas as suas VMs) — limite de %2 Mbps.")
                                .arg(tierLabel(info.detectedTier)).arg(maxMbps)
                        }

                        if (info.detectedSource === "cache")
                            return qsTr("Detectado na última conexão — limite de %1 Mbps.").arg(maxMbps)

                        return qsTr("Ainda não foi possível detectar o seu plano — usando o limite padrão de %1 Mbps. Se a sua VM é um host dedicado, escolha 'Host dedicado' acima.").arg(maxMbps)
                    }

                    // Troca explícita no seletor "Tipo de plano": recalcula o teto e leva o
                    // bitrate pro valor recomendado do tipo escolhido (igual ao app Android).
                    function applyProfile() {
                        updateMaxBitrate()
                        var recommendedKbps = LauncherApi.recommendedBitrateKbps()
                        if (recommendedKbps > 0)
                            StreamingPreferences.bitrateKbps = Math.min(recommendedKbps, maxMbps * 1000)
                        syncFromPreferences()
                    }

                    // Reads StreamingPreferences.bitrateKbps (which may be an uncapped "default"
                    // value just computed by a resolution/FPS/YUV444 change elsewhere on this
                    // page), clamps it into whole Mbps within [from, to], and updates the spin
                    // box. Replaces the old fixed-tier ComboBox's selectClosestTier().
                    //
                    // Only writes the (possibly clamped) result back to StreamingPreferences when
                    // "to" is a confirmed ceiling, or when clamping didn't actually change
                    // anything. computerStateChanged fires repeatedly in the background (PC
                    // status polling), and until the launcher/backend confirms the real ceiling
                    // for this host, "to" is just the local GPU-string fallback (25/50). Without
                    // this guard, a poll landing before that confirmation arrives would clamp a
                    // legitimately higher saved bitrate (e.g. 60 Mbps on a 100 Mbps physical host)
                    // down to the fallback and persist that lower value permanently - the real
                    // ceiling arriving moments later can no longer restore what was overwritten.
                    function syncFromPreferences() {
                        syncingFromPreferences = true
                        var mbps = Math.round(StreamingPreferences.bitrateKbps / 1000)

                        // Self-heal a bitrate that an older build poisoned down to the 1 Mbps
                        // floor (see preferencesLoaded above). Once the real ceiling is
                        // confirmed by the launcher/backend, an implausible <= 1 Mbps saved
                        // value is treated as "unset" and restored to the host's recommended
                        // default (cloud 25 / physical 50) instead of being clamped to - and
                        // re-persisted at - 1 Mbps. Guarded by maxMbpsConfirmed so an
                        // unconfirmed fallback ceiling never triggers the heal.
                        if (maxMbpsConfirmed && mbps <= 1) {
                            var recommendedMbps = Math.round(LauncherApi.recommendedBitrateKbps() / 1000)
                            if (recommendedMbps > mbps)
                                mbps = recommendedMbps
                        }

                        var clamped = Math.max(from, Math.min(to, mbps))
                        value = clamped
                        syncingFromPreferences = false

                        if (maxMbpsConfirmed || clamped === mbps) {
                            StreamingPreferences.bitrateKbps = clamped * 1000
                        }
                    }

                    onValueModified: {
                        StreamingPreferences.bitrateKbps = value * 1000
                    }

                    onValueChanged: {
                        // "to" shrinking (e.g. GPU tier info arriving after this page was
                        // already open, or dropping from high-tier to standard) can silently
                        // re-clamp "value" without going through syncFromPreferences(). Persist
                        // that clamp only when the new ceiling is confirmed by the launcher/
                        // backend (maxMbpsConfirmed) - an unconfirmed GPU-heuristic fallback
                        // ceiling must not permanently overwrite a legitimately higher saved
                        // bitrate, since the real ceiling can still arrive moments later and
                        // needs the original value to still be there to restore.
                        if (preferencesLoaded && !syncingFromPreferences && (!updatingMaxBitrate || maxMbpsConfirmed)) {
                            StreamingPreferences.bitrateKbps = value * 1000
                        }
                    }

                    Component.onCompleted: {
                        updateMaxBitrate()
                        syncFromPreferences()

                        // The real value is now loaded, so onValueChanged may persist genuine
                        // user/programmatic changes from here on (see preferencesLoaded above).
                        preferencesLoaded = true

                        // GPU model info may not have arrived yet from /serverinfo if this
                        // page is opened right after launch - re-check whenever a computer's
                        // state is refreshed so the 50 Mbps cap can unlock (or, if switching
                        // to a lower-tier host, re-clamp) without needing to close/reopen
                        // Settings.
                        ComputerManager.computerStateChanged.connect(function() {
                            updateMaxBitrate()
                            syncFromPreferences()
                        })

                        // O tipo da VM (host dedicado/cloud) só chega quando o launcher carrega
                        // as máquinas, e muda quando o usuário troca de VM no seletor.
                        LauncherApi.machinesChanged.connect(function() {
                            updateMaxBitrate()
                            syncFromPreferences()
                        })
                    }
                }

                Label {
                    width: parent.width
                    id: windowModeTitle
                    text: qsTr("Display mode")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                    visible: SystemProperties.hasDesktopEnvironment
                }

                SpaceComboBox {
                    function createModel() {
                        var model = Qt.createQmlObject('import QtQuick 2.0; ListModel {}', parent, '')

                        model.append({
                                         text: qsTr("Fullscreen"),
                                         val: StreamingPreferences.WM_FULLSCREEN
                                     })

                        model.append({
                                         text: qsTr("Borderless windowed"),
                                         val: StreamingPreferences.WM_FULLSCREEN_DESKTOP
                                     })

                        model.append({
                                         text: qsTr("Windowed"),
                                         val: StreamingPreferences.WM_WINDOWED
                                     })


                        // Set the recommended option based on the OS
                        for (var i = 0; i < model.count; i++) {
                            var thisWm = model.get(i).val;
                            if (thisWm === StreamingPreferences.recommendedFullScreenMode) {
                                model.get(i).text += " " + qsTr("(Recommended)")
                                model.move(i, 0, 1)
                                break
                            }
                        }

                        return model
                    }


                    // This is used on initialization and upon retranslation
                    function reinitialize() {
                        if (!visible) {
                            // Do nothing if the control won't even be visible
                            return
                        }

                        model = createModel()
                        currentIndex = 0

                        // Set the current value based on the saved preferences
                        var savedWm = StreamingPreferences.windowMode
                        for (var i = 0; i < model.count; i++) {
                             var thisWm = model.get(i).val;
                             if (savedWm === thisWm) {
                                 currentIndex = i
                                 break
                             }
                        }

                        activated(currentIndex)
                    }

                    Component.onCompleted: {
                        reinitialize()
                        languageChanged.connect(reinitialize)
                    }

                    id: windowModeComboBox
                    visible: SystemProperties.hasDesktopEnvironment
                    enabled: !SystemProperties.rendererAlwaysFullScreen
                    hoverEnabled: true
                    textRole: "text"
                    onActivated: {
                        StreamingPreferences.windowMode = model.get(currentIndex).val
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Fullscreen generally provides the best performance, but borderless windowed may work better with features like macOS Spaces, Alt+Tab, screenshot tools, on-screen overlays, etc.")
                }

                SpaceCheckBox {
                    id: vsyncCheck
                    width: parent.width
                    hoverEnabled: true
                    text: qsTr("V-Sync")
                    font.pointSize:  12
                    checked: StreamingPreferences.enableVsync
                    onCheckedChanged: {
                        StreamingPreferences.enableVsync = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Disabling V-Sync allows sub-frame rendering latency, but it can display visible tearing")
                }

                SpaceCheckBox {
                    id: framePacingCheck
                    width: parent.width
                    hoverEnabled: true
                    text: qsTr("Frame pacing")
                    font.pointSize:  12
                    enabled: StreamingPreferences.enableVsync
                    checked: StreamingPreferences.enableVsync && StreamingPreferences.framePacing
                    onCheckedChanged: {
                        StreamingPreferences.framePacing = checked
                    }
                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Frame pacing reduces micro-stutter by delaying frames that come in too early")
                }
            }
        }

        GroupBox {

            id: audioSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/volume.svg"; text: qsTr("Audio Settings"); accentColor: "#4572fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                Label {
                    width: parent.width
                    id: resAudioTitle
                    text: qsTr("Audio configuration")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                SpaceComboBox {
                    // ignore setting the index at first, and actually set it when the component is loaded
                    Component.onCompleted: {
                        var saved_audio = StreamingPreferences.audioConfig
                        currentIndex = 0
                        for (var i = 0; i < audioListModel.count; i++) {
                            var el_audio = audioListModel.get(i).val;
                            if (saved_audio === el_audio) {
                                currentIndex = i
                                break
                            }
                        }
                        activated(currentIndex)
                    }

                    id: audioComboBox
                    textRole: "text"
                    model: ListModel {
                        id: audioListModel
                        ListElement {
                            text: qsTr("Stereo")
                            val: StreamingPreferences.AC_STEREO
                        }
                        ListElement {
                            text: qsTr("5.1 surround sound")
                            val: StreamingPreferences.AC_51_SURROUND
                        }
                        ListElement {
                            text: qsTr("7.1 surround sound")
                            val: StreamingPreferences.AC_71_SURROUND
                        }
                    }
                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated : {
                        StreamingPreferences.audioConfig = audioListModel.get(currentIndex).val
                    }
                }


                SpaceCheckBox {
                    id: audioPcCheck
                    width: parent.width
                    text: qsTr("Mute host PC speakers while streaming")
                    font.pointSize: 12
                    checked: !StreamingPreferences.playAudioOnHost
                    onCheckedChanged: {
                        StreamingPreferences.playAudioOnHost = !checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("You must restart any game currently in progress for this setting to take effect")
                }

                SpaceCheckBox {
                    id: muteOnFocusLossCheck
                    width: parent.width
                    text: qsTr("Mute audio stream when Space Connect is not the active window")
                    font.pointSize: 12
                    visible: SystemProperties.hasDesktopEnvironment
                    checked: StreamingPreferences.muteOnFocusLoss
                    onCheckedChanged: {
                        StreamingPreferences.muteOnFocusLoss = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Mutes Space Connect's audio when you Alt+Tab out of the stream or click on a different window.")
                }

                Row {
                    width: parent.width
                    spacing: 6

                    Image {
                        source: "qrc:/res/icons/microphone.svg"
                        width: 16
                        height: 16
                        sourceSize: Qt.size(16, 16)
                        anchors.verticalCenter: micForwardingCheck.verticalCenter
                    }

                    SpaceCheckBox {
                        id: micForwardingCheck
                        width: parent.width - 22
                        text: qsTr("Forward this PC's microphone to the host (Experimental)")
                        font.pointSize: 12
                        checked: StreamingPreferences.enableMicForwarding
                        onCheckedChanged: {
                            StreamingPreferences.enableMicForwarding = checked
                        }

                        ToolTip.delay: 1000
                        ToolTip.timeout: 10000
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Sends audio from your microphone to a virtual microphone on the host PC, so it can be picked up by voice chat or other apps running there.") + "\n\n" +
                                      qsTr("Requires the \"Space Connect Mic Bridge\" companion program (and a virtual audio cable) installed and running on the host PC.")
                    }
                }

                Label {
                    width: parent.width
                    id: micDeviceTitle
                    text: qsTr("Microphone input device")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                    enabled: micForwardingCheck.checked
                }

                SpaceComboBox {
                    id: micDeviceComboBox
                    enabled: micForwardingCheck.checked
                    textRole: "text"

                    model: ListModel {
                        id: micDeviceListModel
                    }

                    // Picking the wrong input device (e.g. a webcam mic instead of a headset
                    // mic) is a common cause of "mic forwarding does nothing" - letting the
                    // user explicitly choose avoids relying on whatever the OS considers the
                    // current default recording device.
                    function rebuildModel() {
                        var savedDevice = StreamingPreferences.micCaptureDeviceName

                        micDeviceListModel.clear()
                        micDeviceListModel.append({"text": qsTr("Automatic (Recommended)"), "deviceName": ""})

                        var devices = SystemProperties.getAudioCaptureDeviceNames()
                        for (var i = 0; i < devices.length; i++) {
                            micDeviceListModel.append({"text": devices[i], "deviceName": devices[i]})
                        }

                        currentIndex = 0
                        for (var j = 0; j < micDeviceListModel.count; j++) {
                            if (micDeviceListModel.get(j).deviceName === savedDevice) {
                                currentIndex = j
                                break
                            }
                        }

                        recalculateWidth()
                    }

                    onActivated: {
                        StreamingPreferences.micCaptureDeviceName = micDeviceListModel.get(currentIndex).deviceName
                    }

                    Component.onCompleted: {
                        rebuildModel()
                        languageChanged.connect(rebuildModel)
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Choose which microphone to capture and forward. If forwarding doesn't seem to work, try selecting your microphone explicitly here instead of Automatic.")
                }

                // Medidor de nível estilo Discord: o usuário vê na hora se o
                // mic certo está captando, sem precisar entrar numa sessão pra
                // descobrir que estava mudo/no dispositivo errado. Captura é
                // 100% local (nada é enviado pra VM no teste).
                RowLayout {
                    width: parent.width
                    spacing: 10
                    visible: micForwardingCheck.checked

                    Button {
                        id: micTestButton
                        text: micTesting ? qsTr("Parar teste") : qsTr("Testar microfone")
                        font.pointSize: 11
                        onClicked: {
                            if (micTesting) {
                                MicLevelTester.stopTesting()
                            } else {
                                var idx = micDeviceComboBox.currentIndex
                                var dev = idx > 0 ? micDeviceListModel.get(idx).deviceName : ""
                                MicLevelTester.startTesting(dev)
                            }
                        }
                    }

                    // Barrinha de nível ao vivo
                    Rectangle {
                        Layout.fillWidth: true
                        height: 14
                        radius: 7
                        color: "#272133"
                        border.color: "#3a2d52"
                        border.width: 1
                        visible: micTesting

                        Rectangle {
                            id: micLevelFill
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.margins: 2
                            radius: 5
                            width: Math.max(0, (parent.width - 4) * micLevelValue)
                            // verde → amarelo → vermelho conforme o volume
                            color: micLevelValue < 0.5 ? "#2dd4a0" : (micLevelValue < 0.8 ? "#fbbf24" : "#f87171")

                            Behavior on width { NumberAnimation { duration: 60 } }
                        }
                    }
                }

                Label {
                    visible: micTesting
                    text: qsTr("Fale algo — a barra deve se mexer. Se não mexer, troque o dispositivo acima.")
                    color: "#9793aa"
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    width: parent.width
                }
            }
        }

        GroupBox {
            id: hostSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/server-2.svg"; text: qsTr("Host Settings"); accentColor: "#FB923C" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                SpaceCheckBox {
                    id: optimizeGameSettingsCheck
                    width: parent.width
                    text: qsTr("Optimize game settings for streaming")
                    font.pointSize:  12
                    checked: StreamingPreferences.gameOptimizations
                    onCheckedChanged: {
                        StreamingPreferences.gameOptimizations = checked
                    }
                }

                SpaceCheckBox {
                    id: quitAppAfter
                    width: parent.width
                    text: qsTr("Quit app on host PC after ending stream")
                    font.pointSize: 12
                    checked: StreamingPreferences.quitAppAfter
                    onCheckedChanged: {
                        StreamingPreferences.quitAppAfter = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("This will close the app or game you are streaming when you end your stream. You will lose any unsaved progress!")
                }
            }
        }

        GroupBox {
            id: uiSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/palette.svg"; text: qsTr("UI Settings"); accentColor: "#a482fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                SpaceCheckBox {
                    text: qsTr("Reduce connection animations")
                    checked: accessibilitySettings.reduceMotion
                    onToggled: accessibilitySettings.reduceMotion = checked
                    width: parent.width
                }

                SpaceCheckBox {
                    id: hideGuestMenuCheck
                    text: qsTr("Hide the stream side menu")
                    checked: StreamingPreferences.hideStreamGuestMenu
                    onToggled: StreamingPreferences.hideStreamGuestMenu = checked
                    width: parent.width
                    hoverEnabled: true
                    ToolTip.delay: 1000
                    ToolTip.timeout: 6000
                    ToolTip.visible: hovered
                    ToolTip.text: Qt.platform.os === "osx" || Qt.platform.os === "macos"
                                  ? qsTr("Hides the side menu (Windows keys, screen, guests) shown while streaming. You can also toggle it live with Cmd+Shift+M.")
                                  : qsTr("Hides the side menu (Windows keys, screen, guests) shown while streaming. You can also toggle it live with Ctrl+Alt+Shift+H.")
                }

                Label {
                    width: parent.width
                    text: qsTr("My keys (stream side menu)")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                CustomKeyEditor {
                    objectName: "settingsCustomKeys"
                    width: parent.width
                    store: StreamingPreferences
                }

                SpaceCheckBox {
                    id: macCmdAsCtrlCheck
                    visible: Qt.platform.os === "osx" || Qt.platform.os === "macos"
                    text: qsTr("Cmd works as Ctrl in the remote Windows")
                    checked: StreamingPreferences.macCmdAsCtrl
                    onToggled: StreamingPreferences.macCmdAsCtrl = checked
                    width: parent.width
                    hoverEnabled: true
                    ToolTip.delay: 1000
                    ToolTip.timeout: 6000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Cmd+C, Cmd+V, Cmd+Z… arrive as Ctrl+C, Ctrl+V, Ctrl+Z. Turn off to use Cmd as the Windows key. Option is always Alt.")
                }

                Label {
                    width: parent.width
                    id: languageTitle
                    text: qsTr("Language")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                SpaceComboBox {
                    // ignore setting the index at first, and actually set it when the component is loaded
                    Component.onCompleted: {
                        var saved_language = StreamingPreferences.language
                        currentIndex = 0
                        for (var i = 0; i < languageListModel.count; i++) {
                            var el_language = languageListModel.get(i).val;
                            if (saved_language === el_language) {
                                currentIndex = i
                                break
                            }
                        }

                        activated(currentIndex)
                    }

                    id: languageComboBox
                    textRole: "text"
                    model: ListModel {
                        id: languageListModel
                        ListElement {
                            text: qsTr("Automatic")
                            val: StreamingPreferences.LANG_AUTO
                        }
                        ListElement {
                            text: "Deutsch" // German
                            val: StreamingPreferences.LANG_DE
                        }
                        ListElement {
                            text: "English"
                            val: StreamingPreferences.LANG_EN
                        }
                        ListElement {
                            text: "Français" // French
                            val: StreamingPreferences.LANG_FR
                        }
                        ListElement {
                            text: "简体中文" // Simplified Chinese
                            val: StreamingPreferences.LANG_ZH_CN
                        }
                        ListElement {
                            text: "Norwegian Bokmål"
                            val: StreamingPreferences.LANG_NB_NO
                        }
                        ListElement {
                            text: "русский" // Russian
                            val: StreamingPreferences.LANG_RU
                        }
                        ListElement {
                            text: "Español" // Spanish
                            val: StreamingPreferences.LANG_ES
                        }
                        ListElement {
                            text: "日本語" // Japanese
                            val: StreamingPreferences.LANG_JA
                        }
                        ListElement {
                            text: "Tiếng Việt" // Vietnamese
                            val: StreamingPreferences.LANG_VI
                        }
                        ListElement {
                            text: "ภาษาไทย" // Thai
                            val: StreamingPreferences.LANG_TH
                        }
                        ListElement {
                            text: "한국어" // Korean
                            val: StreamingPreferences.LANG_KO
                        }
                        ListElement {
                            text: "Magyar" // Hungarian
                            val: StreamingPreferences.LANG_HU
                        }
                        ListElement {
                            text: "Nederlands" // Dutch
                            val: StreamingPreferences.LANG_NL
                        }
                        ListElement {
                            text: "Svenska" // Swedish
                            val: StreamingPreferences.LANG_SV
                        }
                        ListElement {
                            text: "Türkçe" // Turkish
                            val: StreamingPreferences.LANG_TR
                        }
                        /* ListElement {
                            text: "Українська" // Ukrainian
                            val: StreamingPreferences.LANG_UK
                        } */
                        ListElement {
                            text: "繁體中文" // Traditional Chinese
                            val: StreamingPreferences.LANG_ZH_TW
                        }
                        ListElement {
                            text: "Português" // Portuguese
                            val: StreamingPreferences.LANG_PT
                        }
                        ListElement {
                            text: "Português do Brasil" // Brazilian Portuguese
                            val: StreamingPreferences.LANG_PT_BR
                        }
                        ListElement {
                            text: "Ελληνικά" // Greek
                            val: StreamingPreferences.LANG_EL
                        }
                        ListElement {
                            text: "Italiano" // Italian
                            val: StreamingPreferences.LANG_IT
                        }
                        /* ListElement {
                            text: "हिन्दी, हिंदी" // Hindi
                            val: StreamingPreferences.LANG_HI
                        } */
                        ListElement {
                            text: "Język polski" // Polish
                            val: StreamingPreferences.LANG_PL
                        }
                        ListElement {
                            text: "Čeština" // Czech
                            val: StreamingPreferences.LANG_CS
                        }
                        /* ListElement {
                            text: "עִבְרִית" // Hebrew
                            val: StreamingPreferences.LANG_HE
                        } */
                        /* ListElement {
                            text: "کرمانجیی خواروو" // Central Kurdish
                            val: StreamingPreferences.LANG_CKB
                        } */
                        /* ListElement {
                            text: "Lietuvių kalba" // Lithuanian
                            val: StreamingPreferences.LANG_LT
                        } */
                        /* ListElement {
                            text: "Eesti" // Estonian
                            val: StreamingPreferences.LANG_ET
                        } */
                    }
                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated : {
                        // Retranslating is expensive, so only do it if the language actually changed
                        var new_language = languageListModel.get(currentIndex).val
                        if (StreamingPreferences.language !== new_language) {
                            StreamingPreferences.language = languageListModel.get(currentIndex).val
                            if (!StreamingPreferences.retranslate()) {
                                ToolTip.show(qsTr("You must restart Space Connect for this change to take effect"), 5000)
                            }
                            else {
                                // Force the back operation to pop any AppView pages that exist.
                                // The AppView stops working after retranslate() for some reason.
                                window.clearOnBack = true

                                // Signal other controls to adjust their text
                                languageChanged()
                            }
                        }
                    }
                }

                Label {
                    width: parent.width
                    id: uiDisplayModeTitle
                    text: qsTr("GUI display mode")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                    visible: SystemProperties.hasDesktopEnvironment
                }

                SpaceComboBox {
                    // ignore setting the index at first, and actually set it when the component is loaded
                    Component.onCompleted: {
                        if (!visible) {
                            // Do nothing if the control won't even be visible
                            return
                        }

                        var saved_uidisplaymode = StreamingPreferences.uiDisplayMode
                        currentIndex = 0
                        for (var i = 0; i < uiDisplayModeListModel.count; i++) {
                            var el_uidisplaymode = uiDisplayModeListModel.get(i).val;
                            if (saved_uidisplaymode === el_uidisplaymode) {
                                currentIndex = i
                                break
                            }
                        }

                        activated(currentIndex)
                    }

                    id: uiDisplayModeComboBox
                    visible: SystemProperties.hasDesktopEnvironment
                    textRole: "text"
                    model: ListModel {
                        id: uiDisplayModeListModel
                        ListElement {
                            text: qsTr("Windowed")
                            val: StreamingPreferences.UI_WINDOWED
                        }
                        ListElement {
                            text: qsTr("Maximized")
                            val: StreamingPreferences.UI_MAXIMIZED
                        }   
                        ListElement {
                            text: qsTr("Fullscreen")
                            val: StreamingPreferences.UI_FULLSCREEN
                        }
                    }
                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated : {
                        StreamingPreferences.uiDisplayMode = uiDisplayModeListModel.get(currentIndex).val
                    }
                }

                SpaceCheckBox {
                    id: connectionWarningsCheck
                    width: parent.width
                    text: qsTr("Show connection quality warnings")
                    font.pointSize: 12
                    checked: StreamingPreferences.connectionWarnings
                    onCheckedChanged: {
                        StreamingPreferences.connectionWarnings = checked
                    }
                }

                SpaceCheckBox {
                    visible: SystemProperties.hasDiscordIntegration
                    id: discordPresenceCheck
                    width: parent.width
                    text: qsTr("Discord Rich Presence integration")
                    font.pointSize: 12
                    checked: StreamingPreferences.richPresence
                    onCheckedChanged: {
                        StreamingPreferences.richPresence = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Updates your Discord status to display the name of the game you're streaming.")
                }

                SpaceCheckBox {
                    id: keepAwakeCheck
                    width: parent.width
                    text: qsTr("Keep the display awake while streaming")
                    font.pointSize: 12
                    checked: StreamingPreferences.keepAwake
                    onCheckedChanged: {
                        StreamingPreferences.keepAwake = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Prevents the screensaver from starting or the display from going to sleep while streaming.")
                }
            }
        }

        GroupBox {
            id: sessionNotifyGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/baseline-warning-24px.svg"; text: qsTr("Session Notifications"); accentColor: "#e8c85a" }
            font.pointSize: 12

            // Mesma categoria/chaves lidas no main.qml (motor de notificação).
            Settings {
                id: sessionNotifySettings
                category: "sessionNotify"
                property bool notifyOnReady: true
                property bool soundOnReady: true
                property bool notifyBeforeEnd: true
                property bool soundBeforeEnd: true
            }

            Column {
                anchors.fill: parent
                spacing: 5

                SpaceCheckBox {
                    width: parent.width
                    text: qsTr("Notify when the machine is ready")
                    font.pointSize: 12
                    checked: sessionNotifySettings.notifyOnReady
                    onCheckedChanged: sessionNotifySettings.notifyOnReady = checked
                }

                SpaceCheckBox {
                    width: parent.width
                    text: qsTr("Play a sound when the machine is ready")
                    font.pointSize: 12
                    checked: sessionNotifySettings.soundOnReady
                    onCheckedChanged: sessionNotifySettings.soundOnReady = checked
                }

                SpaceCheckBox {
                    width: parent.width
                    text: qsTr("Notify 5 minutes before the machine shuts down")
                    font.pointSize: 12
                    checked: sessionNotifySettings.notifyBeforeEnd
                    onCheckedChanged: sessionNotifySettings.notifyBeforeEnd = checked

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Gives you time to save your game before the session ends.")
                }

                SpaceCheckBox {
                    width: parent.width
                    text: qsTr("Play a sound before the machine shuts down")
                    font.pointSize: 12
                    checked: sessionNotifySettings.soundBeforeEnd
                    onCheckedChanged: sessionNotifySettings.soundBeforeEnd = checked
                }
            }
        }
    }

    Column {
        padding: 10
        rightPadding: 20
        anchors.left: settingsColumn1.right
        id: settingsColumn2
        width: settingsPage.width / 2
        spacing: 15

        GroupBox {
            id: inputSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/mouse.svg"; text: qsTr("Input Settings"); accentColor: "#4572fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                SpaceCheckBox {
                    id: absoluteMouseCheck
                    hoverEnabled: true
                    width: parent.width
                    text: qsTr("Optimize mouse for remote desktop instead of games")
                    font.pointSize:  12
                    checked: StreamingPreferences.absoluteMouseMode
                    onCheckedChanged: {
                        StreamingPreferences.absoluteMouseMode = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 10000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("This enables seamless mouse control without capturing the client's mouse cursor. It is ideal for remote desktop usage but will not work in most games.") + " " +
                                  qsTr("You can toggle this while streaming using Ctrl+Alt+Shift+M.") + "\n\n" +
                                  qsTr("NOTE: Due to a bug in GameStream, this option may not work properly if your host PC has multiple monitors.")
                }

                Row {
                    spacing: 5
                    width: parent.width

                    SpaceCheckBox {
                        id: captureSysKeysCheck
                        hoverEnabled: true
                        text: qsTr("Capture system keyboard shortcuts")
                        font.pointSize: 12
                        enabled: SystemProperties.hasDesktopEnvironment
                        checked: StreamingPreferences.captureSysKeysMode !== StreamingPreferences.CSK_OFF || !SystemProperties.hasDesktopEnvironment

                        ToolTip.delay: 1000
                        ToolTip.timeout: 10000
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("This enables the capture of system-wide keyboard shortcuts like Alt+Tab that would normally be handled by the client OS while streaming.") + "\n\n" +
                                      qsTr("NOTE: Certain keyboard shortcuts like Ctrl+Alt+Del on Windows cannot be intercepted by any application, including Space Connect.")
                    }

                    SpaceComboBox {
                        // ignore setting the index at first, and actually set it when the component is loaded
                        Component.onCompleted: {
                            if (!visible) {
                                // Do nothing if the control won't even be visible
                                return
                            }

                            var saved_syskeysmode = StreamingPreferences.captureSysKeysMode
                            currentIndex = 0
                            for (var i = 0; i < captureSysKeysModeListModel.count; i++) {
                                var el_syskeysmode = captureSysKeysModeListModel.get(i).val;
                                if (saved_syskeysmode === el_syskeysmode) {
                                    currentIndex = i
                                    break
                                }
                            }

                            activated(currentIndex)
                        }

                        enabled: captureSysKeysCheck.checked && captureSysKeysCheck.enabled
                        textRole: "text"
                        model: ListModel {
                            id: captureSysKeysModeListModel
                            ListElement {
                                text: qsTr("in fullscreen")
                                val: StreamingPreferences.CSK_FULLSCREEN
                            }
                            ListElement {
                                text: qsTr("always")
                                val: StreamingPreferences.CSK_ALWAYS
                            }
                        }

                        function updatePref() {
                            if (!enabled) {
                                StreamingPreferences.captureSysKeysMode = StreamingPreferences.CSK_OFF
                            }
                            else {
                                StreamingPreferences.captureSysKeysMode = captureSysKeysModeListModel.get(currentIndex).val
                            }
                        }

                        // ::onActivated must be used, as it only listens for when the index is changed by a human
                        onActivated: {
                            updatePref()
                        }

                        // This handles transition of the checkbox state
                        onEnabledChanged: {
                            updatePref()
                        }
                    }
                }

                SpaceCheckBox {
                    id: absoluteTouchCheck
                    hoverEnabled: true
                    width: parent.width
                    text: qsTr("Use touchscreen as a virtual trackpad")
                    font.pointSize:  12
                    checked: !StreamingPreferences.absoluteTouchMode
                    onCheckedChanged: {
                        StreamingPreferences.absoluteTouchMode = !checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("When checked, the touchscreen acts like a trackpad. When unchecked, the touchscreen will directly control the mouse pointer.")
                }

                SpaceCheckBox {
                    id: swapMouseButtonsCheck
                    hoverEnabled: true
                    width: parent.width
                    text: qsTr("Swap left and right mouse buttons")
                    font.pointSize:  12
                    checked: StreamingPreferences.swapMouseButtons
                    onCheckedChanged: {
                        StreamingPreferences.swapMouseButtons = checked
                    }
                }

                SpaceCheckBox {
                    id: reverseScrollButtonsCheck
                    hoverEnabled: true
                    width: parent.width
                    text: qsTr("Reverse mouse scrolling direction")
                    font.pointSize: 12
                    checked: StreamingPreferences.reverseScrollDirection
                    onCheckedChanged: {
                        StreamingPreferences.reverseScrollDirection = checked
                    }
                }
            }
        }

        GroupBox {
            id: gamepadSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/device-gamepad-2.svg"; text: qsTr("Gamepad Settings"); accentColor: "#FB923C" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                SpaceCheckBox {
                    id: swapFaceButtonsCheck
                    width: parent.width
                    text: qsTr("Swap A/B and X/Y gamepad buttons")
                    font.pointSize: 12
                    checked: StreamingPreferences.swapFaceButtons
                    onCheckedChanged: {
                        StreamingPreferences.swapFaceButtons = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("This switches gamepads into a Nintendo-style button layout")
                }

                SpaceCheckBox {
                    id: singleControllerCheck
                    width: parent.width
                    text: qsTr("Force gamepad #1 always connected")
                    font.pointSize:  12
                    checked: !StreamingPreferences.multiController
                    onCheckedChanged: {
                        StreamingPreferences.multiController = !checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Forces a single gamepad to always stay connected to the host, even if no gamepads are actually connected to this PC.") + " " +
                                  qsTr("Only enable this option when streaming a game that doesn't support gamepads being connected after startup.")
                }

                SpaceCheckBox {
                    id: gamepadMouseCheck
                    hoverEnabled: true
                    width: parent.width
                    text: qsTr("Enable mouse control with gamepads by holding the 'Start' button")
                    font.pointSize: 12
                    checked: StreamingPreferences.gamepadMouse
                    onCheckedChanged: {
                        StreamingPreferences.gamepadMouse = checked
                    }
                }

                SpaceCheckBox {
                    id: backgroundGamepadCheck
                    width: parent.width
                    text: qsTr("Process gamepad input when Space Connect is in the background")
                    font.pointSize: 12
                    visible: SystemProperties.hasDesktopEnvironment
                    checked: StreamingPreferences.backgroundGamepad
                    onCheckedChanged: {
                        StreamingPreferences.backgroundGamepad = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Allows Space Connect to capture gamepad inputs even if it's not the current window in focus")
                }
            }
        }

        GroupBox {
            id: advancedSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/adjustments-horizontal.svg"; text: qsTr("Advanced Settings"); accentColor: "#a482fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 5

                Label {
                    width: parent.width
                    id: resVDSTitle
                    text: qsTr("Video decoder")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                SpaceComboBox {
                    // ignore setting the index at first, and actually set it when the component is loaded
                    Component.onCompleted: {
                        var saved_vds = StreamingPreferences.videoDecoderSelection
                        currentIndex = 0
                        for (var i = 0; i < decoderListModel.count; i++) {
                            var el_vds = decoderListModel.get(i).val;
                            if (saved_vds === el_vds) {
                                currentIndex = i
                                break
                            }
                        }
                        activated(currentIndex)
                    }

                    id: decoderComboBox
                    textRole: "text"
                    model: ListModel {
                        id: decoderListModel
                        ListElement {
                            text: qsTr("Automatic (Recommended)")
                            val: StreamingPreferences.VDS_AUTO
                        }
                        ListElement {
                            text: qsTr("Force software decoding")
                            val: StreamingPreferences.VDS_FORCE_SOFTWARE
                        }
                        ListElement {
                            text: qsTr("Force hardware decoding")
                            val: StreamingPreferences.VDS_FORCE_HARDWARE
                        }
                    }
                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated: {
                        if (enabled) {
                            StreamingPreferences.videoDecoderSelection = decoderListModel.get(currentIndex).val
                        }
                    }
                }

                Label {
                    width: parent.width
                    id: resVCCTitle
                    text: qsTr("Video codec")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                Label {
                    width: parent.width
                    id: resVCCdesc
                    text: qsTr("HEVC runs normally on our current T4 hosts. AV1 requires a newer GPU (L4, RTX 3080 Ti, or A10) and may not be available on older hardware.")
                    font.pointSize: 9
                    wrapMode: Text.Wrap
                }

                SpaceComboBox {
                    // ignore setting the index at first, and actually set it when the component is loaded
                    Component.onCompleted: {
                        var saved_vcc = StreamingPreferences.videoCodecConfig

                        // Default to HEVC (relevant if HDR is enabled or the saved value is an
                        // old/removed option like Automatic or H.264, where we will match none
                        // of the codecs in the list)
                        currentIndex = 0

                        for(var i = 0; i < codecListModel.count; i++) {
                            var el_vcc = codecListModel.get(i).val;
                            if (saved_vcc === el_vcc) {
                                currentIndex = i
                                break
                            }
                        }

                        activated(currentIndex)
                    }

                    id: codecComboBox
                    textRole: "text"
                    model: ListModel {
                        id: codecListModel
                        ListElement {
                            text: qsTr("HEVC (H.265)")
                            val: StreamingPreferences.VCC_FORCE_HEVC
                        }
                        ListElement {
                            text: qsTr("AV1 (Experimental)")
                            val: StreamingPreferences.VCC_FORCE_AV1
                        }
                        ListElement {
                            // H.264 de volta: é o único codec que o host serve quando a
                            // GPU morre (libx264 sem NVENC). Quem toma "Unknown format"
                            // (error -3) por conta disso força aqui e volta a jogar.
                            text: qsTr("H.264 (compatibility)")
                            val: StreamingPreferences.VCC_FORCE_H264
                        }
                    }
                    // ::onActivated must be used, as it only listens for when the index is changed by a human
                    onActivated : {
                        if (enabled) {
                            StreamingPreferences.videoCodecConfig = codecListModel.get(currentIndex).val
                        }
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 8000
                    ToolTip.visible: hovered
                    ToolTip.text: currentIndex === 1 ?
                                      qsTr("AV1 needs a newer GPU (L4, RTX 3080 Ti, or A10) on the host.")
                                    : currentIndex === 2 ?
                                      qsTr("H.264 is the fallback codec — use it if the stream fails with 'Unknown format' (host without GPU).")
                                    :
                                      qsTr("HEVC works normally on our current T4 hosts.")
                }

                SpaceCheckBox {
                    id: enableHdr
                    width: parent.width
                    text: qsTr("Enable HDR (Experimental)")
                    font.pointSize: 12

                    enabled: SystemProperties.supportsHdr
                    checked: enabled && StreamingPreferences.enableHdr
                    onCheckedChanged: {
                        StreamingPreferences.enableHdr = checked
                    }

                    // Updating StreamingPreferences.videoCodecConfig is handled above

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: enabled ?
                                      qsTr("The stream will be HDR-capable, but some games may require an HDR monitor on your host PC to enable HDR mode.")
                                    :
                                      qsTr("HDR streaming is not supported on this PC.")
                }

                SpaceCheckBox {
                    id: enableYUV444
                    width: parent.width
                    text: qsTr("Enable YUV 4:4:4 (Experimental)")
                    font.pointSize: 12

                    checked: StreamingPreferences.enableYUV444
                    onCheckedChanged: {
                        // This is called on init, so only reset to default bitrate when checked state changes.
                        if (StreamingPreferences.enableYUV444 != checked) {
                            StreamingPreferences.enableYUV444 = checked
                            StreamingPreferences.bitrateKbps = StreamingPreferences.getDefaultBitrate(StreamingPreferences.width,
                                                                                                      StreamingPreferences.height,
                                                                                                      StreamingPreferences.fps,
                                                                                                      StreamingPreferences.enableYUV444);
                            bitrateSpinBox.syncFromPreferences()
                        }
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: enabled ?
                                      qsTr("Good for streaming desktop and text-heavy games, but not recommended for fast-paced games.")
                                    :
                                      qsTr("YUV 4:4:4 is not supported on this PC.")
                }

                SpaceCheckBox {
                    id: detectNetworkBlocking
                    width: parent.width
                    text: qsTr("Automatically detect blocked connections (Recommended)")
                    font.pointSize: 12
                    checked: StreamingPreferences.detectNetworkBlocking
                    onCheckedChanged: {
                        StreamingPreferences.detectNetworkBlocking = checked
                    }
                }

                SpaceCheckBox {
                    id: showPerformanceOverlay
                    width: parent.width
                    text: qsTr("Show performance stats while streaming")
                    font.pointSize: 12
                    checked: StreamingPreferences.showPerformanceOverlay
                    onCheckedChanged: {
                        StreamingPreferences.showPerformanceOverlay = checked
                    }

                    ToolTip.delay: 1000
                    ToolTip.timeout: 5000
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Display real-time stream performance information while streaming.") + "\n\n" +
                                  qsTr("You can toggle it at any time while streaming using Ctrl+Alt+Shift+S or Select+L1+R1+X.") + "\n\n" +
                                  qsTr("The performance overlay is not supported on Steam Link or Raspberry Pi.")
                }
            }
        }

        GroupBox {
            id: accountSettingsGroupBox
            width: (parent.width - (parent.leftPadding + parent.rightPadding))
            padding: 12
            label: SectionHeader { iconSource: "qrc:/res/icons/user-circle.svg"; text: qsTr("Account"); accentColor: "#4572fa" }
            font.pointSize: 12

            Column {
                anchors.fill: parent
                spacing: 10

                Label {
                    width: parent.width
                    text: LauncherApi.loggedIn ? (LauncherApi.email ? qsTr("Signed in as %1").arg(LauncherApi.email) : qsTr("Signed in"))
                                               : qsTr("Not signed in")
                    font.pointSize: 12
                    wrapMode: Text.Wrap
                }

                Button {
                    text: qsTr("Sign Out")
                    visible: LauncherApi.loggedIn
                    onClicked: {
                        // A navegação pra tela de login é centralizada no
                        // main.qml (reativa ao loggedInChanged). Fazer replace
                        // manual aqui ALÉM do handler duplicava a LoginView —
                        // cada instância abria o próprio modal de 2FA.
                        LauncherApi.logout()
                        window.showLoginView()
                    }
                }
            }
        }
    }
}
