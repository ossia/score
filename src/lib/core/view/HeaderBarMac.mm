#include <core/view/HeaderBar.hpp>

#include <QWindow>

#import <AppKit/AppKit.h>

namespace score
{
static NSWindow* nativeWindow(QWindow& window)
{
  return reinterpret_cast<NSView*>(window.winId()).window;
}

void setupIntegratedTitleBar(QWindow& window, bool fullScreen)
{
  NSWindow* w = nativeWindow(window);
  if(!w)
    return;
  w.titleVisibility = NSWindowTitleHidden;
  w.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;

  // An empty toolbar is what makes the system give the title bar a toolbar's
  // height, its buttons centred in it. In full screen it would be a band of
  // its own over the window.
  if(fullScreen)
  {
    w.toolbar = nil;
  }
  else if(!w.toolbar)
  {
    NSToolbar* bar = [[NSToolbar alloc] initWithIdentifier:@"ossia.score.header"];
    bar.allowsUserCustomization = NO;
    w.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
    w.toolbar = bar;
#if !__has_feature(objc_arc)
    [bar release];
#endif
  }
}

int windowButtonsWidth(QWindow& window)
{
  NSWindow* w = nativeWindow(window);
  if(!w || (w.styleMask & NSWindowStyleMaskFullScreen))
    return 0;
  NSButton* last = [w standardWindowButton:NSWindowZoomButton];
  if(!last || last.hidden)
    return 0;
  const NSRect r = [last convertRect:last.bounds toView:nil];
  return int(NSMaxX(r)) + 12;
}

double windowButtonsCenter(QWindow& window)
{
  NSWindow* w = nativeWindow(window);
  if(!w || (w.styleMask & NSWindowStyleMaskFullScreen))
    return 0.;
  NSButton* button = [w standardWindowButton:NSWindowCloseButton];
  if(!button || button.hidden)
    return 0.;
  const NSRect r = [button convertRect:button.bounds toView:nil];
  return NSHeight(w.frame) - NSMidY(r);
}

void titleBarDoubleClicked(QWindow& window)
{
  NSWindow* w = nativeWindow(window);
  NSString* action =
      [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
  if([action isEqualToString:@"None"])
    return;
  if([action isEqualToString:@"Minimize"])
    [w performMiniaturize:nil];
  else
    [w performZoom:nil];
}
}
