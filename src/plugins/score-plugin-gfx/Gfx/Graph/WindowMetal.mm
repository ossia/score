#include <QWindow>

#include <TargetConditionals.h>

#if TARGET_OS_OSX
#include <AppKit/AppKit.h>
#include <QuartzCore/CAMetalLayer.h>
#endif

namespace score::gfx
{
void setMetalDisplaySync(QWindow& window, bool sync)
{
#if TARGET_OS_OSX
  auto* view = (__bridge NSView*)reinterpret_cast<void*>(window.winId());
  if([view.layer isKindOfClass:[CAMetalLayer class]])
    static_cast<CAMetalLayer*>(view.layer).displaySyncEnabled = sync ? YES : NO;
#endif
}
}
