#include "streamkeys.h"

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
    QVector<Stroke> result;
    char mods = 0;
    for (short vk : combo.keys) {
        mods |= modifierFor(vk);
        result.append({vk, true, mods});
    }
    for (int i = combo.keys.size() - 1; i >= 0; i--) {
        const short vk = combo.keys[i];
        mods &= ~modifierFor(vk);
        result.append({vk, false, mods});
    }
    return result;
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
