#include <QtTest>
#include "../streaming/streammenustate.h"
#include "../streaming/streamkeys.h"

class StreamMenuTest : public QObject
{
    Q_OBJECT
    static SDL_Event button(Uint32 type, Uint8 button = SDL_BUTTON_LEFT) {
        SDL_Event event{};
        event.type = type;
        event.button.button = button;
        return event;
    }
    static SDL_Event key(Uint32 type, SDL_Scancode key) {
        SDL_Event event{};
        event.type = type;
        event.key.keysym.scancode = key;
        event.key.keysym.sym = key == SDL_SCANCODE_ESCAPE ? SDLK_ESCAPE : SDLK_RETURN;
        return event;
    }

private slots:
    void guestWindowNeverRequiresSwitchingOutOfExclusiveFullscreen() {
        QCOMPARE(StreamMenuState::fullscreenFlags(SDL_WINDOW_FULLSCREEN, true), Uint32(SDL_WINDOW_FULLSCREEN_DESKTOP));
        QCOMPARE(StreamMenuState::fullscreenFlags(SDL_WINDOW_FULLSCREEN_DESKTOP, true), Uint32(SDL_WINDOW_FULLSCREEN_DESKTOP));
        QCOMPARE(StreamMenuState::fullscreenFlags(0, true), Uint32(0));
        QCOMPARE(StreamMenuState::fullscreenFlags(SDL_WINDOW_FULLSCREEN, false), Uint32(SDL_WINDOW_FULLSCREEN));
    }

    void externalClickClosesWithoutForwardingEitherHalfOrRecapturingEarly() {
        StreamMenuState menu;
        menu.open(true);
        QVERIFY(menu.isOpen());
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONDOWN)));
        QVERIFY(!menu.isOpen());
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP)));
        QVERIFY(menu.takeCaptureRestore(true));
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(!menu.consume(button(SDL_MOUSEBUTTONDOWN)));
    }

    void freeCursorStaysFreeAfterClosing() {
        StreamMenuState menu;
        menu.open(false);
        menu.close(true);
        QVERIFY(!menu.takeCaptureRestore(true));
        menu.open(false);
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONDOWN)));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP)));
        QVERIFY(!menu.takeCaptureRestore(true));
    }

    void escapeAndOtherMenuKeyReleasesDoNotReachTheHost() {
        StreamMenuState menu;
        menu.open(true);
        QVERIFY(menu.consume(key(SDL_KEYDOWN, SDL_SCANCODE_RETURN)));
        QVERIFY(menu.consume(key(SDL_KEYDOWN, SDL_SCANCODE_ESCAPE)));
        QVERIFY(!menu.isOpen());
        QVERIFY(menu.consume(key(SDL_KEYUP, SDL_SCANCODE_ESCAPE)));
        QVERIFY(menu.consume(key(SDL_KEYUP, SDL_SCANCODE_RETURN)));
        QVERIFY(!menu.consume(key(SDL_KEYDOWN, SDL_SCANCODE_RETURN)));
    }

    void altTabPreventsCaptureAndConsumesAPendingClosingClick() {
        StreamMenuState menu;
        menu.open(true);
        menu.focusLeftApplication();
        QVERIFY(!menu.isOpen());
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONDOWN)));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP)));
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(!menu.consume(button(SDL_MOUSEBUTTONDOWN)));
    }

    void losingFocusDuringClosingGestureDoesNotStealItBack() {
        StreamMenuState menu;
        menu.open(true);
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONDOWN)));
        menu.focusLeftApplication();
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP)));
        QVERIFY(!menu.takeCaptureRestore(false));
        QVERIFY(!menu.takeCaptureRestore(true));
    }

    void heldButtonsDelayRestoringCaptureUntilAllAreReleased() {
        StreamMenuState menu;
        menu.open(true, SDL_BUTTON_LMASK | SDL_BUTTON_RMASK);
        menu.close(true);
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP)));
        QVERIFY(!menu.takeCaptureRestore(true));
        QVERIFY(menu.consume(button(SDL_MOUSEBUTTONUP, SDL_BUTTON_RIGHT)));
        QVERIFY(!menu.takeCaptureRestore(false));
        QVERIFY(menu.takeCaptureRestore(true));
    }

    void outsideTouchIsConsumedUntilRelease() {
        StreamMenuState menu;
        menu.open(true);
        SDL_Event touch{};
        touch.type = SDL_FINGERDOWN;
        touch.tfinger.touchId = 4;
        touch.tfinger.fingerId = 12;
        QVERIFY(menu.consume(touch));
        QVERIFY(!menu.isOpen());
        QVERIFY(!menu.takeCaptureRestore(true));
        touch.type = SDL_FINGERMOTION;
        QVERIFY(menu.consume(touch));
        touch.type = SDL_FINGERUP;
        QVERIFY(menu.consume(touch));
        QVERIFY(menu.takeCaptureRestore(true));
    }

    void aTouchHeldBeforeOpeningCannotLeakOrRestoreCaptureAfterClosing() {
        StreamMenuState menu;
        SDL_Event touch{};
        touch.type = SDL_FINGERDOWN;
        touch.tfinger.touchId = 4;
        touch.tfinger.fingerId = 12;
        QVERIFY(!menu.consume(touch));
        menu.open(true);
        menu.close(true);
        QVERIFY(!menu.takeCaptureRestore(true));
        touch.type = SDL_FINGERMOTION;
        QVERIFY(menu.consume(touch));
        touch.type = SDL_FINGERUP;
        QVERIFY(menu.consume(touch));
        QVERIFY(menu.takeCaptureRestore(true));
    }

    void releasesOfKeysHeldBeforeOpeningStayLocal() {
        StreamMenuState menu;
        QVERIFY(!menu.consume(key(SDL_KEYDOWN, SDL_SCANCODE_RETURN)));
        menu.open(true);
        menu.close(true);
        QVERIFY(menu.consume(key(SDL_KEYUP, SDL_SCANCODE_RETURN)));
        QVERIFY(!menu.consume(key(SDL_KEYDOWN, SDL_SCANCODE_RETURN)));
    }

    void eventsFromAnOldSessionCannotOperateTheNewMenu() {
        auto event = StreamMenuState::event(41, StreamMenuState::Toggle);
        StreamMenuState::Command action = StreamMenuState::CloseExternal;
        QVERIFY(!StreamMenuState::command(event, 42, action));
        QVERIFY(StreamMenuState::command(event, 41, action));
        QCOMPARE(action, StreamMenuState::Toggle);
        event.user.code = 0;
        QVERIFY(!StreamMenuState::command(event, 41, action));
    }

    // ---- Windows key combos sent from the side menu ----
    void comboTableHasTheRequiredWindowsCommands() {
        const char* required[] = {"win", "win_d", "win_e", "win_r", "win_tab", "alt_tab", "alt_f4", "esc",
                                  "ctrl_alt_del", "ctrl_shift_esc", "win_shift_s", "print_screen"};
        for (const char* id : required) QVERIFY2(StreamKeys::indexOf(id) >= 0, id);
        QCOMPARE(StreamKeys::indexOf("win_l"), -1);
        QSet<QString> ids;
        for (const auto& combo : StreamKeys::combos()) {
            QVERIFY(!combo.keys.isEmpty());
            QVERIFY(QString::fromLatin1(combo.label).size() > 0);
            QVERIFY(QString::fromLatin1(combo.keysText).size() > 0);
            QVERIFY2(!ids.contains(combo.id), combo.id);
            ids.insert(combo.id);
        }
    }

    void comboPressesInOrderAndReleasesInReverseWithCorrectModifiers() {
        using S = StreamKeys::Stroke;
        const auto cad = StreamKeys::strokes(StreamKeys::combos()[StreamKeys::indexOf("ctrl_alt_del")]);
        const QVector<S> expectedCad = {
            {0xA2, true, 0x02}, {0xA4, true, 0x06}, {0x2E, true, 0x06},
            {0x2E, false, 0x06}, {0xA4, false, 0x02}, {0xA2, false, 0x00}};
        QCOMPARE(cad, expectedCad);
        const auto winShiftS = StreamKeys::strokes(StreamKeys::combos()[StreamKeys::indexOf("win_shift_s")]);
        const QVector<S> expectedSnip = {
            {0x5B, true, 0x08}, {0xA0, true, 0x09}, {0x53, true, 0x09},
            {0x53, false, 0x09}, {0xA0, false, 0x08}, {0x5B, false, 0x00}};
        QCOMPARE(winShiftS, expectedSnip);
        const auto start = StreamKeys::strokes(StreamKeys::combos()[StreamKeys::indexOf("win")]);
        const QVector<S> expectedStart = {{0x5B, true, 0x08}, {0x5B, false, 0x00}};
        QCOMPARE(start, expectedStart);
        const auto print = StreamKeys::strokes(StreamKeys::combos()[StreamKeys::indexOf("print_screen")]);
        const QVector<S> expectedPrint = {{0x2C, true, 0x00}, {0x2C, false, 0x00}};
        QCOMPARE(print, expectedPrint);
        // Every combo ends with nothing held.
        for (const auto& combo : StreamKeys::combos()) {
            const auto s = StreamKeys::strokes(combo);
            QCOMPARE(s.size(), combo.keys.size() * 2);
            QCOMPARE(int(s.last().modifiers), 0);
        }
    }

    // ---- macOS Cmd -> Ctrl mapping ----
    void cmdActsAsCtrlWhenEnabled() {
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LGUI, true, false)), 0x02);
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LGUI, true, true)), 0x02);
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_RGUI | KMOD_LSHIFT, true, true)), 0x03);
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_LGUI, true, false), short(0xA2));
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_RGUI, true, true), short(0xA3));
        // Option is Alt, Ctrl stays Ctrl.
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LALT, true, true)), 0x04);
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LCTRL | KMOD_LGUI, true, false)), 0x02);
    }

    void cmdKeepsMoonlightWinBehaviourWhenDisabled() {
        // Moonlight: GUI is the Win key only while system keys are captured, otherwise dropped.
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LGUI, false, true)), 0x08);
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LGUI, false, false)), 0x00);
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_LGUI, false, true), short(0x5B));
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_RGUI, false, true), short(0x5C));
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_LGUI, false, false), short(0));
        QCOMPARE(StreamKeys::guiKeyCode(SDL_SCANCODE_A, true, true), short(0));
        QCOMPARE(int(StreamKeys::mapModifiers(KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT, false, false)), 0x07);
    }

    void menuVisibilityHotkeyIsCmdShiftMOnMacAndCtrlAltShiftHEverywhere() {
        QVERIFY(StreamKeys::isMenuVisibilityHotkey(SDLK_m, SDL_SCANCODE_M, KMOD_LGUI | KMOD_LSHIFT, true));
        QVERIFY(!StreamKeys::isMenuVisibilityHotkey(SDLK_m, SDL_SCANCODE_M, KMOD_LGUI | KMOD_LSHIFT, false));
        QVERIFY(!StreamKeys::isMenuVisibilityHotkey(SDLK_m, SDL_SCANCODE_M, KMOD_LGUI, true));
        // Ctrl+Alt+Shift+M stays Moonlight's mouse-mode toggle.
        QVERIFY(!StreamKeys::isMenuVisibilityHotkey(SDLK_m, SDL_SCANCODE_M, KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT, true));
        QVERIFY(StreamKeys::isMenuVisibilityHotkey(SDLK_h, SDL_SCANCODE_H, KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT, false));
        QVERIFY(StreamKeys::isMenuVisibilityHotkey(SDLK_h, SDL_SCANCODE_H, KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT, true));
        QVERIFY(!StreamKeys::isMenuVisibilityHotkey(SDLK_h, SDL_SCANCODE_H, KMOD_LCTRL | KMOD_LSHIFT, false));
        // Non-latin layout: physical M key still works.
        QVERIFY(StreamKeys::isMenuVisibilityHotkey(SDLK_UNKNOWN, SDL_SCANCODE_M, KMOD_RGUI | KMOD_RSHIFT, true));
    }

    // ---- Menu visibility rules (every session gets the menu; guests section is owner-only) ----
    void menuIsOfferedOnPositionedWindowSystemsForEverySession() {
        QVERIFY(StreamMenuState::menuSupported(QStringLiteral("windows")));
        QVERIFY(StreamMenuState::menuSupported(QStringLiteral("xcb")));
        QVERIFY(StreamMenuState::menuSupported(QStringLiteral("cocoa")));
        QVERIFY(!StreamMenuState::menuSupported(QStringLiteral("wayland")));
        QVERIFY(!StreamMenuState::menuSupported(QStringLiteral("eglfs")));
        QVERIFY(!StreamMenuState::menuSupported(QStringLiteral("offscreen")));
    }

    void handleVisibilityRules() {
        StreamMenuState::Visibility v;
        v.supported = v.firstFrame = v.revealed = v.streamFocused = true;
        QVERIFY(StreamMenuState::handleVisible(v));
        auto hidden = v; hidden.userHidden = true;
        QVERIFY(!StreamMenuState::handleVisible(hidden));
        auto unfocused = v; unfocused.streamFocused = false;
        QVERIFY(!StreamMenuState::handleVisible(unfocused));
        unfocused.open = true;
        QVERIFY(StreamMenuState::handleVisible(unfocused));
        auto minimized = v; minimized.minimized = true;
        QVERIFY(!StreamMenuState::handleVisible(minimized));
        auto exclusive = v; exclusive.exclusiveFullscreen = true;
        QVERIFY(!StreamMenuState::handleVisible(exclusive));
        auto early = v; early.firstFrame = false;
        QVERIFY(!StreamMenuState::handleVisible(early));
        auto unsupported = v; unsupported.supported = false;
        QVERIFY(!StreamMenuState::handleVisible(unsupported));
    }

    void guestsSectionIsOwnerOnly() {
        QVERIFY(StreamMenuState::guestsSectionAvailable(true, true));
        QVERIFY(!StreamMenuState::guestsSectionAvailable(true, false));
        QVERIFY(!StreamMenuState::guestsSectionAvailable(false, false));
    }

    // ---- Window modes from the "Tela" section ----
    void windowModesMapToSdlFlags() {
        QCOMPARE(StreamMenuState::sdlFlagsForMode(StreamMenuState::ModeFullscreen, true), Uint32(SDL_WINDOW_FULLSCREEN));
        QCOMPARE(StreamMenuState::sdlFlagsForMode(StreamMenuState::ModeFullscreen, false), Uint32(SDL_WINDOW_FULLSCREEN_DESKTOP));
        QCOMPARE(StreamMenuState::sdlFlagsForMode(StreamMenuState::ModeFullscreenDesktop, true), Uint32(SDL_WINDOW_FULLSCREEN_DESKTOP));
        QCOMPARE(StreamMenuState::sdlFlagsForMode(StreamMenuState::ModeWindowed, true), Uint32(0));
        QCOMPARE(StreamMenuState::modeForWindowFlags(SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN), int(StreamMenuState::ModeFullscreen));
        QCOMPARE(StreamMenuState::modeForWindowFlags(SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN), int(StreamMenuState::ModeFullscreenDesktop));
        QCOMPARE(StreamMenuState::modeForWindowFlags(SDL_WINDOW_SHOWN), int(StreamMenuState::ModeWindowed));
    }

    void menuActionEventsCarryTheirArgumentAndSession() {
        SDL_Event e = StreamMenuState::actionEvent(7, StreamMenuState::ActionSendKeys, 3);
        StreamMenuState::Action action;
        int arg = -1;
        QVERIFY(StreamMenuState::action(e, 7, action, arg));
        QCOMPARE(action, StreamMenuState::ActionSendKeys);
        QCOMPARE(arg, 3);
        QVERIFY(!StreamMenuState::action(e, 8, action, arg));
        StreamMenuState::Command command;
        QVERIFY(!StreamMenuState::command(e, 7, command));
    }

    // ---- User-defined keys ("Minhas teclas") ----
    void customKeyValidation() {
        using namespace StreamKeys;
        QCOMPARE(validateCustomKey(ModCtrl | ModShift, VkEscape), CustomOk);
        QCOMPARE(validateCustomKey(0, 0x41), CustomOk);                 // plain "A"
        QCOMPARE(validateCustomKey(ModMeta, 0), CustomOk);              // Win alone
        QCOMPARE(validateCustomKey(ModCtrl, 0), CustomNeedsKey);        // modifiers only
        QCOMPARE(validateCustomKey(ModMeta | ModShift, 0), CustomNeedsKey);
        QCOMPARE(validateCustomKey(0, 0), CustomNeedsKey);
        QCOMPARE(validateCustomKey(0, VkLControl), CustomInvalidKey);   // modifier as the key
        QCOMPARE(validateCustomKey(0, 0x07), CustomInvalidKey);
        QCOMPARE(validateCustomKey(0x10, 0x41), CustomInvalidKey);
        // F1-F24, arrows, PrtSc are selectable.
        QCOMPARE(keyName(0x70), QStringLiteral("F1"));
        QCOMPARE(keyName(0x87), QStringLiteral("F24"));
        QCOMPARE(keyName(0x25), QStringLiteral("Left"));
        QCOMPARE(keyName(VkSnapshot), QStringLiteral("PrtSc"));
        QSet<short> seen;
        for (const auto& c : keyChoices()) { QVERIFY(!seen.contains(c.vk)); seen.insert(c.vk); QVERIFY(modifierFor(c.vk) == 0); }
    }

    void customKeySendsModifiersThenKeyAndReleasesInReverse() {
        using namespace StreamKeys;
        const CustomKey key{QStringLiteral("Salvar tudo"), char(ModCtrl | ModShift), 0x53};
        QCOMPARE(customKeySequence(key), (QVector<short>{VkLControl, VkLShift, 0x53}));
        QCOMPARE(customKeyText(key), QStringLiteral("Ctrl + Shift + S"));
        const QVector<Stroke> expected = {{VkLControl, true, 0x02}, {VkLShift, true, 0x03}, {0x53, true, 0x03},
                                          {0x53, false, 0x03}, {VkLShift, false, 0x02}, {VkLControl, false, 0x00}};
        QCOMPARE(strokes(customKeySequence(key)), expected);
        const CustomKey all{QString(), char(ModCtrl | ModAlt | ModShift | ModMeta), 0x70};
        QCOMPARE(customKeyText(all), QStringLiteral("Ctrl + Alt + Shift + Win + F1"));
        QCOMPARE(strokes(customKeySequence(all)).last().modifiers, char(0));
        const CustomKey win{QString(), char(ModMeta), 0};
        QCOMPARE(customKeySequence(win), QVector<short>{VkLWin});
        char m; short vk;
        unpackCustomKey(packCustomKey(char(ModCtrl | ModMeta), 0x87), m, vk);
        QCOMPARE(int(m), ModCtrl | ModMeta);
        QCOMPARE(vk, short(0x87));
    }

    void customKeysRoundTripAndRejectGarbage() {
        using namespace StreamKeys;
        const QVector<CustomKey> keys = {
            {QStringLiteral("Salvar"), char(ModCtrl), 0x53},
            {QStringLiteral("Ação ✓ \"aspas\""), char(ModMeta), 0},
            {QString(), 0, 0x7B},
        };
        QCOMPARE(parseCustomKeys(serializeCustomKeys(keys)), keys);
        QVERIFY(parseCustomKeys(QString()).isEmpty());
        QVERIFY(parseCustomKeys(QStringLiteral("not json")).isEmpty());
        QVERIFY(parseCustomKeys(QStringLiteral("{\"n\":1}")).isEmpty());
        const auto mixed = parseCustomKeys(QStringLiteral(
            "[{\"n\":\"ok\",\"m\":2,\"k\":65},{\"n\":\"mods\",\"m\":2,\"k\":0},{\"m\":99,\"k\":65},{\"n\":\"x\",\"m\":0,\"k\":999},\"str\"]"));
        QCOMPARE(mixed.size(), 1);
        QCOMPARE(mixed.first().name, QStringLiteral("ok"));
        // Invalid entries are never written and the list is capped.
        QVector<CustomKey> many;
        for (int i = 0; i < MaxCustomKeys + 5; i++) many.append({QString::number(i), char(ModCtrl), 0x41});
        many.insert(3, {QStringLiteral("bad"), char(ModCtrl), 0});
        const auto capped = parseCustomKeys(serializeCustomKeys(many));
        QCOMPARE(capped.size(), MaxCustomKeys);
        for (const auto& k : capped) QVERIFY(k.name != QStringLiteral("bad"));
        const QString longName(100, QLatin1Char('x'));
        QCOMPARE(parseCustomKeys(serializeCustomKeys({{longName, 0, 0x41}})).first().name.size(), MaxCustomNameLength);
    }

    void physicalKeyCaptureMapsQtKeys() {
        QCOMPARE(StreamKeys::vkFromQtKey(Qt::Key_A), short(0x41));
        QCOMPARE(StreamKeys::vkFromQtKey(Qt::Key_7), short(0x37));
        QCOMPARE(StreamKeys::vkFromQtKey(Qt::Key_F24), short(0x87));
        QCOMPARE(StreamKeys::vkFromQtKey(Qt::Key_Escape), short(0x1B));
        QCOMPARE(StreamKeys::vkFromQtKey(Qt::Key_Control), short(0));
        for (int k : {Qt::Key_A, Qt::Key_9, Qt::Key_F13, Qt::Key_Down, Qt::Key_Print, Qt::Key_Backslash})
            QVERIFY(!StreamKeys::keyName(StreamKeys::vkFromQtKey(k)).isEmpty());
    }

    void placementHandlesScaledAndNegativeOriginDisplays_data() {
        QTest::addColumn<QRect>("stream");
        QTest::addColumn<QRect>("native");
        QTest::addColumn<QRect>("logical");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("primary-150-percent") << QRect(150, 90, 1500, 900) << QRect(0, 0, 2880, 1620)
            << QRect(0, 0, 1920, 1080) << QRect(100, 60, 1000, 600);
        QTest::newRow("second-monitor-200-percent") << QRect(2240, 180, 1920, 1080) << QRect(1920, 0, 3840, 2160)
            << QRect(1920, 0, 1920, 1080) << QRect(2080, 90, 960, 540);
        QTest::newRow("left-monitor") << QRect(-2400, 180, 1280, 720) << QRect(-2560, 0, 2560, 1440)
            << QRect(-2048, 0, 2048, 1152) << QRect(-1920, 144, 1024, 576);
    }

    void placementHandlesScaledAndNegativeOriginDisplays() {
        QFETCH(QRect, stream);
        QFETCH(QRect, native);
        QFETCH(QRect, logical);
        QFETCH(QRect, expected);
        QCOMPARE(StreamMenuState::logicalBounds(stream, native, logical), expected);
    }
};

QTEST_APPLESS_MAIN(StreamMenuTest)
#include "stream_menu_test.moc"
