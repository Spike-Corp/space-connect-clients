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
QVector<Stroke> strokes(const QVector<short>& keys);
char modifierFor(short vk);

// ---- User-defined keys ("Minhas teclas") ----
// Modifiers use the Modifier bits above (ModMeta = Win). vk 0 = modifiers only,
// which is valid just for Win alone (opens Start).
struct CustomKey
{
    QString name;
    char modifiers = 0;
    short vk = 0;
    bool operator==(const CustomKey& o) const { return name == o.name && modifiers == o.modifiers && vk == o.vk; }
};
constexpr int MaxCustomKeys = 20;
constexpr int MaxCustomNameLength = 40;
enum CustomKeyError { CustomOk = 0, CustomNeedsKey = 1, CustomTooMany = 2, CustomInvalidKey = 3 };

struct KeyChoice { short vk; const char* name; };
// Keys the user can pick from a list (letters, digits, F1-F24, arrows, editing keys...).
const QVector<KeyChoice>& keyChoices();
QString keyName(short vk);
CustomKeyError validateCustomKey(char modifiers, short vk);
// Ctrl, Alt, Shift, Win, then the key.
QVector<short> customKeySequence(const CustomKey& key);
QString customKeyText(const CustomKey& key); // e.g. "Ctrl + Shift + Esc"
// Compact JSON for the preferences. Parsing drops invalid entries and caps at MaxCustomKeys.
QString serializeCustomKeys(const QVector<CustomKey>& keys);
QVector<CustomKey> parseCustomKeys(const QString& data);
// Packs a key into one int for the SDL user event (and back).
int packCustomKey(char modifiers, short vk);
void unpackCustomKey(int packed, char& modifiers, short& vk);
// Physical-key capture helper (Qt::Key -> VK), 0 when unsupported.
short vkFromQtKey(int qtKey);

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
