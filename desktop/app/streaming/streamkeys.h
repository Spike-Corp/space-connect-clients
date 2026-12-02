#pragma once

#include <QString>
#include <QVector>
#include <SDL.h>

// Pure (SDL-window-free) helpers for the in-stream side menu:
// - the table of Windows key combos the menu can send into the VM;
// - the macOS Cmd/Option -> Windows modifier mapping;
// - the "show/hide the whole side menu" hotkey predicate.
// Everything here is unit tested in app/tests/stream_menu_test.cpp.
namespace StreamKeys
{
// Same values as MODIFIER_* in Limelight.h (static_assert'ed in keyboard.cpp).
enum Modifier : char { ModShift = 0x01, ModCtrl = 0x02, ModAlt = 0x04, ModMeta = 0x08 };

// Windows virtual-key codes used by the combo table.
enum Vk : short {
    VkTab = 0x09, VkEscape = 0x1B, VkSnapshot = 0x2C, VkDelete = 0x2E,
    VkD = 0x44, VkE = 0x45, VkR = 0x52, VkS = 0x53,
    VkLWin = 0x5B, VkRWin = 0x5C, VkF4 = 0x73,
    VkLShift = 0xA0, VkLControl = 0xA2, VkRControl = 0xA3, VkLMenu = 0xA4
};

struct Combo
{
    const char* id;        // stable id (QML objectName suffix, tests)
    const char* label;     // QT_TRANSLATE_NOOP("StreamKeys", ...)
    const char* keysText;  // shown next to the label, e.g. "Win + D"
    QVector<short> keys;   // pressed in this order, released in reverse
};

struct Stroke
{
    short vk;
    bool down;
    char modifiers; // modifier state *after* this stroke, as SDL reports it
    bool operator==(const Stroke& o) const { return vk == o.vk && down == o.down && modifiers == o.modifiers; }
};

const QVector<Combo>& combos();
int indexOf(const char* id);
// Press every key in order, then release in reverse order, tracking the
// modifier flags the same way the normal keyboard path does.
QVector<Stroke> strokes(const Combo& combo);
char modifierFor(short vk);

// macOS keyboard mapping. Cmd is SDL's GUI modifier.
// cmdAsCtrl: Cmd behaves as Ctrl in the VM (Cmd+C -> Ctrl+C).
// systemKeyCapture: Moonlight's existing rule; without it the Win key is never sent.
char mapModifiers(Uint16 sdlMod, bool cmdAsCtrl, bool systemKeyCapture);
// VK for a GUI (Cmd/Win) key press, or 0 to drop it.
short guiKeyCode(SDL_Scancode scancode, bool cmdAsCtrl, bool systemKeyCapture);

// Show/hide the whole side menu: Cmd+Shift+M on macOS (also Ctrl+Option+Shift+H),
// Ctrl+Alt+Shift+H elsewhere (Ctrl+Alt+Shift+M is Moonlight's mouse-mode toggle).
bool isMenuVisibilityHotkey(SDL_Keycode sym, SDL_Scancode scancode, Uint16 sdlMod, bool macOS);
}
