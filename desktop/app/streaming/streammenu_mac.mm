#import <AppKit/AppKit.h>

#include "streammenu_mac.h"

#include <QWindow>

void StreamMenuMac::keepAboveFullscreen(QWindow* menu, void* streamNsWindow)
{
    if (!menu) return;
    NSView* view = reinterpret_cast<NSView*>(menu->winId());
    NSWindow* window = view.window;
    if (!window) return;

    NSWindowCollectionBehavior behavior = window.collectionBehavior;
    behavior &= ~(NSWindowCollectionBehaviorFullScreenPrimary | NSWindowCollectionBehaviorMoveToActiveSpace);
    behavior |= NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary
            | NSWindowCollectionBehaviorIgnoresCycle;
    window.collectionBehavior = behavior;

    NSInteger level = NSFloatingWindowLevel;
    NSWindow* stream = (__bridge NSWindow*)streamNsWindow;
    if (stream && stream.level >= level) level = stream.level + 1;
    if (window.level != level) window.level = level;
}
