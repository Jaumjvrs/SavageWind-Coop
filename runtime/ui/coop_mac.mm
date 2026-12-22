// (MACFULL, GitHub #132 "fullscreen doesn't seem to work") Split screen on a Mac is two windows of two programs, so
// neither can use the system's own fullscreen (that is one window in a Space of its own). They took the usable area, and
// the menu bar and the Dock stayed around them. Now the two halves cover the whole display and both bars hide while one
// of the two games is the program in front; they slide in when the pointer touches their edge, and are back as soon as
// another program is in front. The system does this per program, so each player's game asks for it.
// A display with a camera notch: the halves start below it (it would cover player 2's hearts with left / right), and
// player 1's game puts a black strip there, as the system's fullscreen does.
// SAVAGEWIND_COOP_MACFULL=0: the usable area, as before. Main thread only (runtime/window_size.c, coop_split_linux.inc).
#ifdef __APPLE__
#import <AppKit/AppKit.h>
#include <stdlib.h>

extern "C" bool coop_mac_full_on(void) {
    const char *v = getenv("SAVAGEWIND_COOP_MACFULL");
    return !v || v[0] != '0';
}

// The main display's height taken by the notch, in points (0: none).
extern "C" int coop_mac_notch(void) {
    NSScreen *s = NSScreen.screens.firstObject;  // (the one with the menu bar: SDL's primary display)
    if (!s) return 0;
    if (@available(macOS 12.0, *)) return (int)ceil(s.safeAreaInsets.top);
    return 0;
}

// on: hide the bars; strip: also cover the notch's strip (player 1). Off puts everything back.
extern "C" void coop_mac_bars_hide(bool on, bool strip) {
    static NSWindow *black;
    static bool hidden;
    if (on != hidden) {
        hidden = on;
        NSApp.presentationOptions = on ? NSApplicationPresentationAutoHideDock | NSApplicationPresentationAutoHideMenuBar
                                       : NSApplicationPresentationDefault;
    }
    int notch = on && strip ? coop_mac_notch() : 0;
    if (notch <= 0) {
        [black orderOut:nil];
        black = nil;
        return;
    }
    NSRect f = NSScreen.screens.firstObject.frame;  // (origin at the bottom left)
    f.origin.y += f.size.height - notch;
    f.size.height = notch;
    if (!black) {
        black = [[NSWindow alloc] initWithContentRect:f
                                            styleMask:NSWindowStyleMaskBorderless
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
        black.releasedWhenClosed = NO;
        black.backgroundColor = NSColor.blackColor;
        black.ignoresMouseEvents = YES;
    }
    [black setFrame:f display:YES];
    [black orderFront:nil];
}
#endif
