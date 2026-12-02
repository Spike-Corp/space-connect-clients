#include "streamkeys.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QtGlobal>
#include <cstring>

namespace StreamKeys
{
const QVector<Combo>& combos()
{
    // To add a combo, append a row here (and its PT-BR translation in the
    // "StreamKeys" context of app/languages/qml_pt*.ts).
    static const QVector<Combo> table = {
        {"win", QT_TRANSLATE_NOOP("StreamKeys", "Start menu"), "Win", {VkLWin}},
        {"win_d", QT_TRANSLATE_NOOP("StreamKeys", "Show desktop"), "Win + D", {VkLWin, VkD}},
        {"win_e", QT_TRANSLATE_NOOP("StreamKeys", "File Explorer"), "Win + E", {VkLWin, VkE}},
        {"win_r", QT_TRANSLATE_NOOP("StreamKeys", "Run"), "Win + R", {VkLWin, VkR}},
        {"win_tab", QT_TRANSLATE_NOOP("StreamKeys", "Task view"), "Win + Tab", {VkLWin, VkTab}},
        {"alt_tab", QT_TRANSLATE_NOOP("StreamKeys", "Switch window"), "Alt + Tab", {VkLMenu, VkTab}},
        {"alt_f4", QT_TRANSLATE_NOOP("StreamKeys", "Close window"), "Alt + F4", {VkLMenu, VkF4}},
        {"esc", QT_TRANSLATE_NOOP("StreamKeys", "Escape"), "Esc", {VkEscape}},
        {"ctrl_alt_del", QT_TRANSLATE_NOOP("StreamKeys", "Security options"), "Ctrl + Alt + Del", {VkLControl, VkLMenu, VkDelete}},
        {"ctrl_shift_esc", QT_TRANSLATE_NOOP("StreamKeys", "Task Manager"), "Ctrl + Shift + Esc", {VkLControl, VkLShift, VkEscape}},
        {"win_shift_s", QT_TRANSLATE_NOOP("StreamKeys", "Screenshot of an area"), "Win + Shift + S", {VkLWin, VkLShift, VkS}},
        {"print_screen", QT_TRANSLATE_NOOP("StreamKeys", "Print Screen"), "PrtSc", {VkSnapshot}},
    };
    return table;
}

int indexOf(const char* id)
{
    const auto& table = combos();
    for (int i = 0; i < table.size(); i++) {
        if (std::strcmp(table[i].id, id) == 0) return i;
    }
    return -1;
}

char modifierFor(short vk)
{
    switch (vk) {
    case VkLShift: case 0xA1: case 0x10: return ModShift;
    case VkLControl: case VkRControl: case 0x11: return ModCtrl;
    case VkLMenu: case 0xA5: case 0x12: return ModAlt;
    case VkLWin: case VkRWin: return ModMeta;
    default: return 0;
    }
}

QVector<Stroke> strokes(const Combo& combo)
{
    return strokes(combo.keys);
}

QVector<Stroke> strokes(const QVector<short>& keys)
{
    QVector<Stroke> result;
    char mods = 0;
    for (short vk : keys) {
        mods |= modifierFor(vk);
        result.append({vk, true, mods});
    }
    for (int i = keys.size() - 1; i >= 0; i--) {
        const short vk = keys[i];
        mods &= ~modifierFor(vk);
        result.append({vk, false, mods});
    }
    return result;
}

const QVector<KeyChoice>& keyChoices()
{
    static const QVector<KeyChoice> table = [] {
        static const char* letters[] = {"A","B","C","D","E","F","G","H","I","J","K","L","M",
                                        "N","O","P","Q","R","S","T","U","V","W","X","Y","Z"};
        static const char* digits[] = {"0","1","2","3","4","5","6","7","8","9"};
        static const char* fkeys[] = {"F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","F11","F12",
                                      "F13","F14","F15","F16","F17","F18","F19","F20","F21","F22","F23","F24"};
        QVector<KeyChoice> t;
        for (int i = 0; i < 26; i++) t.append({short(0x41 + i), letters[i]});
        for (int i = 0; i < 10; i++) t.append({short(0x30 + i), digits[i]});
        for (int i = 0; i < 24; i++) t.append({short(0x70 + i), fkeys[i]});
        t += QVector<KeyChoice>{
            {0x0D, "Enter"}, {VkTab, "Tab"}, {VkEscape, "Esc"}, {0x20, "Space"}, {0x08, "Backspace"},
            {VkDelete, "Delete"}, {0x2D, "Insert"}, {0x24, "Home"}, {0x23, "End"},
            {0x21, "PgUp"}, {0x22, "PgDn"}, {0x25, "Left"}, {0x26, "Up"}, {0x27, "Right"}, {0x28, "Down"},
            {VkSnapshot, "PrtSc"}, {0x13, "Pause"}, {0x91, "ScrollLock"}, {0x90, "NumLock"}, {0x14, "CapsLock"},
            {0x5D, "Menu"}, {0xBA, ";"}, {0xBB, "="}, {0xBC, ","}, {0xBD, "-"}, {0xBE, "."}, {0xBF, "/"},
            {0xC0, "`"}, {0xDB, "["}, {0xDC, "\\"}, {0xDD, "]"}, {0xDE, "'"},
            {0xAD, "Mute"}, {0xAE, "Volume -"}, {0xAF, "Volume +"}, {0xB3, "Play/Pause"},
        };
        return t;
    }();
    return table;
}

QString keyName(short vk)
{
    for (const auto& choice : keyChoices()) {
        if (choice.vk == vk) return QString::fromUtf8(choice.name);
    }
    return QString();
}

CustomKeyError validateCustomKey(char modifiers, short vk)
{
    if (modifiers & ~(ModShift | ModCtrl | ModAlt | ModMeta)) return CustomInvalidKey;
    if (vk == 0) return modifiers == ModMeta ? CustomOk : CustomNeedsKey;
    return keyName(vk).isEmpty() ? CustomInvalidKey : CustomOk;
}

QVector<short> customKeySequence(const CustomKey& key)
{
    QVector<short> keys;
    if (key.modifiers & ModCtrl) keys.append(VkLControl);
    if (key.modifiers & ModAlt) keys.append(VkLMenu);
    if (key.modifiers & ModShift) keys.append(VkLShift);
    if (key.modifiers & ModMeta) keys.append(VkLWin);
    if (key.vk) keys.append(key.vk);
    return keys;
}

QString customKeyText(const CustomKey& key)
{
    QStringList parts;
    if (key.modifiers & ModCtrl) parts << QStringLiteral("Ctrl");
    if (key.modifiers & ModAlt) parts << QStringLiteral("Alt");
    if (key.modifiers & ModShift) parts << QStringLiteral("Shift");
    if (key.modifiers & ModMeta) parts << QStringLiteral("Win");
    if (key.vk) parts << keyName(key.vk);
    return parts.join(QStringLiteral(" + "));
}

QString serializeCustomKeys(const QVector<CustomKey>& keys)
{
    QJsonArray array;
    for (const auto& key : keys) {
        if (validateCustomKey(key.modifiers, key.vk) != CustomOk) continue;
        if (array.size() >= MaxCustomKeys) break;
        array.append(QJsonObject{
            {QStringLiteral("n"), key.name.left(MaxCustomNameLength)},
            {QStringLiteral("m"), int(key.modifiers)},
            {QStringLiteral("k"), int(key.vk)},
        });
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QVector<CustomKey> parseCustomKeys(const QString& data)
{
    QVector<CustomKey> keys;
    const QJsonDocument doc = QJsonDocument::fromJson(data.toUtf8());
    if (!doc.isArray()) return keys;
    for (const auto& value : doc.array()) {
        if (keys.size() >= MaxCustomKeys) break;
        const QJsonObject object = value.toObject();
        const int m = object.value(QStringLiteral("m")).toInt(-1);
        const int k = object.value(QStringLiteral("k")).toInt(-1);
        if (m < 0 || m > 0x0F || k < 0 || k > 0xFF) continue;
        CustomKey key{object.value(QStringLiteral("n")).toString().left(MaxCustomNameLength).trimmed(), char(m), short(k)};
        if (validateCustomKey(key.modifiers, key.vk) == CustomOk) keys.append(key);
    }
    return keys;
}

int packCustomKey(char modifiers, short vk)
{
    return (int(quint8(modifiers)) << 16) | int(quint16(vk));
}

void unpackCustomKey(int packed, char& modifiers, short& vk)
{
    modifiers = char((packed >> 16) & 0xFF);
    vk = short(packed & 0xFFFF);
}

short vkFromQtKey(int qtKey)
{
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) return short(0x41 + (qtKey - Qt::Key_A));
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) return short(0x30 + (qtKey - Qt::Key_0));
    if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F24) return short(0x70 + (qtKey - Qt::Key_F1));
    switch (qtKey) {
    case Qt::Key_Return: case Qt::Key_Enter: return 0x0D;
    case Qt::Key_Tab: case Qt::Key_Backtab: return VkTab;
    case Qt::Key_Escape: return VkEscape;
    case Qt::Key_Space: return 0x20;
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Delete: return VkDelete;
    case Qt::Key_Insert: return 0x2D;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_End: return 0x23;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Print: return VkSnapshot;
    case Qt::Key_Pause: return 0x13;
    case Qt::Key_Menu: return 0x5D;
    case Qt::Key_Semicolon: return 0xBA;
    case Qt::Key_Equal: return 0xBB;
    case Qt::Key_Comma: return 0xBC;
    case Qt::Key_Minus: return 0xBD;
    case Qt::Key_Period: return 0xBE;
    case Qt::Key_Slash: return 0xBF;
    case Qt::Key_QuoteLeft: return 0xC0;
    case Qt::Key_BracketLeft: return 0xDB;
    case Qt::Key_Backslash: return 0xDC;
    case Qt::Key_BracketRight: return 0xDD;
    case Qt::Key_Apostrophe: return 0xDE;
    default: return 0;
    }
}

char mapModifiers(Uint16 sdlMod, bool cmdAsCtrl, bool systemKeyCapture)
{
    char modifiers = 0;
    if (sdlMod & KMOD_CTRL) modifiers |= ModCtrl;
    if (sdlMod & KMOD_ALT) modifiers |= ModAlt;   // Option on macOS
    if (sdlMod & KMOD_SHIFT) modifiers |= ModShift;
    if (sdlMod & KMOD_GUI) {
        if (cmdAsCtrl) modifiers |= ModCtrl;
        else if (systemKeyCapture) modifiers |= ModMeta;
    }
    return modifiers;
}

short guiKeyCode(SDL_Scancode scancode, bool cmdAsCtrl, bool systemKeyCapture)
{
    if (scancode != SDL_SCANCODE_LGUI && scancode != SDL_SCANCODE_RGUI) return 0;
    const bool left = scancode == SDL_SCANCODE_LGUI;
    if (cmdAsCtrl) return left ? VkLControl : VkRControl;
    if (!systemKeyCapture) return 0;
    return left ? VkLWin : VkRWin;
}

bool isMenuVisibilityHotkey(SDL_Keycode sym, SDL_Scancode scancode, Uint16 sdlMod, bool macOS)
{
    const bool ctrl = sdlMod & KMOD_CTRL, alt = sdlMod & KMOD_ALT, shift = sdlMod & KMOD_SHIFT, gui = sdlMod & KMOD_GUI;
    if (ctrl && alt && shift && (sym == SDLK_h || scancode == SDL_SCANCODE_H)) return true;
    return macOS && gui && shift && !ctrl && !alt && (sym == SDLK_m || scancode == SDL_SCANCODE_M);
}
}
