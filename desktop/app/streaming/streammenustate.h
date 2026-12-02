#pragma once

#include <QRect>
#include <QSet>
#include <QString>
#include <SDL.h>

class StreamMenuState
{
public:
    enum Command { Toggle, CloseAndReturn, CloseExternal, MenuFocused, MenuUnfocused };
    static constexpr int EventCode = 105;
    static SDL_Event event(Uint32 sessionId, Command command);
    static bool command(const SDL_Event& event, Uint32 sessionId, Command& command);
    static QRect logicalBounds(const QRect& stream, const QRect& display, const QRect& logicalDisplay);
    static Uint32 fullscreenFlags(Uint32 requested, bool controlsAvailable);

    // Side-menu actions (keys, window mode, Cmd->Ctrl, quit) travel to the SDL
    // loop as their own user event so the menu never touches SDL from Qt code.
    enum Action { ActionSendKeys, ActionSetWindowMode, ActionSetCmdAsCtrl, ActionQuit, ActionToggleHidden, ActionSendCustomKey };
    static constexpr int ActionEventCode = 106;
    static SDL_Event actionEvent(Uint32 sessionId, Action action, int argument = 0);
    static bool action(const SDL_Event& event, Uint32 sessionId, Action& action, int& argument);

    // "Tela" section.
    enum WindowMode { ModeFullscreen = 0, ModeFullscreenDesktop = 1, ModeWindowed = 2 };
    static Uint32 sdlFlagsForMode(int mode, bool exclusiveAvailable);
    static int modeForWindowFlags(Uint32 windowFlags);

    // Every stream session (owner or guest) gets the side menu where Qt can
    // position a window over the stream; the guests section stays owner-only.
    static bool menuSupported(const QString& qtPlatformName);
    static bool guestsSectionAvailable(bool hasController, bool ownerSession);
    struct Visibility {
        bool supported = false, userHidden = false, firstFrame = false, revealed = false;
        bool minimized = false, streamFocused = false, open = false, exclusiveFullscreen = false;
    };
    static bool handleVisible(const Visibility& v);

    bool isOpen() const { return m_Open; }
    void open(bool captured, Uint32 pressedButtons = 0);
    void close(bool restoreCapture);
    void focusLeftApplication();
    bool consume(const SDL_Event& event);
    bool takeCaptureRestore(bool streamFocused);

private:
    bool m_Open = false, m_WasCaptured = false, m_RestorePending = false, m_ClosingClick = false;
    Uint32 m_Buttons = 0;
    QSet<SDL_Scancode> m_Keys, m_HeldKeys;
    QSet<QPair<SDL_TouchID, SDL_FingerID>> m_Fingers, m_HeldFingers;
};
