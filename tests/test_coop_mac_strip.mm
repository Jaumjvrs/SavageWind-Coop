// The black strip over a Mac's camera notch (runtime/ui/coop_mac.mm, GitHub #132): it must stay at the very top of the
// display. A plain borderless window is shown next to it, to see whether the system moves that one down.
//   clang++ -fobjc-arc -framework AppKit tests/test_coop_mac_strip.mm runtime/ui/coop_mac.mm -o build/test_coop_mac_strip
//   SAVAGEWIND_COOP_NOTCH=32 build/test_coop_mac_strip
#import <AppKit/AppKit.h>
#include <stdio.h>
extern "C" int coop_mac_notch(void);
extern "C" void coop_mac_bars_hide(bool on, bool strip);
extern "C" void coop_mac_window_flat(void *win, bool flat);
static void pump(double s) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:s];
    while ([end timeIntervalSinceNow] > 0)
        if (NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:end inMode:NSDefaultRunLoopMode dequeue:YES])
            [NSApp sendEvent:e];
}
int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        NSScreen *s = NSScreen.screens.firstObject;
        int notch = coop_mac_notch();
        if (!s || notch <= 0) { puts("SKIP: no display, or no notch (SAVAGEWIND_COOP_NOTCH=32)"); return 0; }
        NSRect f = s.frame;
        f.origin.y += f.size.height - notch, f.size.height = notch;
        NSWindow *plain = [[NSWindow alloc] initWithContentRect:f styleMask:NSWindowStyleMaskBorderless
                                                        backing:NSBackingStoreBuffered defer:NO];
        plain.releasedWhenClosed = NO;
        [plain setFrame:f display:YES];
        [plain orderFront:nil];
        pump(0.5);
        printf("a plain window: wanted at y %.0f, is at %.0f\n", f.origin.y, plain.frame.origin.y);
        [plain orderOut:nil];
        coop_mac_bars_hide(true, true);
        pump(1.0);
        bool ok = false;
        for (NSWindow *w in NSApp.windows)
            if (w != plain && w.visible && NSEqualRects(w.frame, f) && !w.hasShadow) ok = true;
        coop_mac_window_flat((__bridge void *)plain, true);
        bool flat = !plain.hasShadow;
        coop_mac_window_flat((__bridge void *)plain, false);
        flat = flat && plain.hasShadow;
        coop_mac_bars_hide(false, false);
        puts(ok ? "PASS: the strip is at the top of the display" : "FAIL: the strip is not at the top of the display");
        puts(flat ? "PASS: window shadow off and on" : "FAIL: window shadow");
        return ok && flat ? 0 : 1;
    }
}
