// (MACFULL, GitHub #132 "fullscreen doesn't seem to work") Split screen on a Mac is two windows of two programs, so
// neither can use the system's own fullscreen (that is one window in a Space of its own). They took the usable area, and
// the menu bar and the Dock stayed around them. Now the two halves cover the whole display and both bars hide while one
// of the two games is the program in front; they slide in when the pointer touches their edge, and are back as soon as
// another program is in front. The system does this per program, so each player's game asks for it.
// A display with a camera notch: the halves start below it (it would cover player 2's hearts with left / right), and
// player 1's game puts a black strip there, as the system's fullscreen does.
// (2026-12-22, emiyl on #132: "the wallpaper peeks through where the menu bar is") AppKit moves a window that would lie
// under the menu bar's line down below it, so the strip sat behind player 1's half: CoopMacStrip refuses that. The
// halves cast no window shadow on each other either (coop_mac_window_flat).
// SAVAGEWIND_COOP_MACFULL=0: the usable area, as before. SAVAGEWIND_COOP_NOTCH=<points>: a pretend notch (tests). Main thread only (runtime/window_size.c, coop_split_linux.inc).
#ifdef __APPLE__
#import <AppKit/AppKit.h>
#include <stdio.h>
#include <stdlib.h>

@interface CoopMacStrip : NSWindow
@end
@implementation CoopMacStrip
- (NSRect)constrainFrameRect:(NSRect)f toScreen:(NSScreen *)s {
    (void)s;
    return f;
}
@end

extern "C" bool coop_mac_full_on(void) {
    const char *v = getenv("SAVAGEWIND_COOP_MACFULL");
    return !v || v[0] != '0';
}

// The main display's height taken by the notch, in points (0: none).
extern "C" int coop_mac_notch(void) {
    if (const char *v = getenv("SAVAGEWIND_COOP_NOTCH")) return atoi(v);
    NSScreen *s = NSScreen.screens.firstObject;  // (the one with the menu bar: SDL's primary display)
    if (!s) return 0;
    if (@available(macOS 12.0, *)) return (int)ceil(s.safeAreaInsets.top);
    return 0;
}

// A window without / with its shadow (win: the NSWindow, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER).
extern "C" void coop_mac_window_flat(void *win, bool flat) {
    if (win) ((__bridge NSWindow *)win).hasShadow = flat ? NO : YES;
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
        black = [[CoopMacStrip alloc] initWithContentRect:f
                                                styleMask:NSWindowStyleMaskBorderless
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
        black.releasedWhenClosed = NO;
        black.backgroundColor = NSColor.blackColor;
        black.ignoresMouseEvents = YES;
        black.hasShadow = NO;
    }
    [black setFrame:f display:YES];
    [black orderFront:nil];
    NSRect g = black.frame;  // (where the system really put it)
    fprintf(stderr, "[split] the camera notch's strip: %.0fx%.0f at %.0f,%.0f (wanted at %.0f)%s\n", g.size.width,
            g.size.height, g.origin.x, g.origin.y, f.origin.y, g.origin.y == f.origin.y ? "" : ": MOVED");
}
#endif
