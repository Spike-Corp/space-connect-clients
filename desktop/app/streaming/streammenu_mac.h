#pragma once

class QWindow;

namespace StreamMenuMac
{
// Lets the side menu (a Qt tool window) show over the stream in both macOS
// fullscreen flavours: native Spaces fullscreen (needs FullScreenAuxiliary)
// and SDL's non-Spaces fullscreen (SDL raises that window to the shielding
// level, so the menu must sit one level above the stream window).
// streamNsWindow is the SDL stream's NSWindow (may be null).
void keepAboveFullscreen(QWindow* menu, void* streamNsWindow);
}
