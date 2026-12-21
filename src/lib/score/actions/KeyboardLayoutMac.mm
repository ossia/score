#include <score/actions/KeyboardLayout.hpp>

#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

namespace score
{
namespace
{
//! Retained, or null
TISInputSourceRef findLayout(const char* layout) noexcept
{
  if(!layout)
    return TISCopyCurrentKeyboardLayoutInputSource();

  NSDictionary* filter
      = @{(__bridge NSString*)kTISPropertyInputSourceID : @(layout)};
  CFArrayRef found = TISCreateInputSourceList((__bridge CFDictionaryRef)filter, true);
  if(!found)
    return nullptr;
  TISInputSourceRef source{};
  if(CFArrayGetCount(found) > 0)
  {
    source = (TISInputSourceRef)CFArrayGetValueAtIndex(found, 0);
    CFRetain(source);
  }
  CFRelease(found);
  return source;
}
}

std::optional<bool> layoutDigitsNeedShift(const char* layout) noexcept
{
  @autoreleasepool
  {
    TISInputSourceRef source = findLayout(layout);
    if(!source)
      return std::nullopt;

    std::optional<bool> res;
    if(auto data = (CFDataRef)TISGetInputSourceProperty(
           source, kTISPropertyUnicodeKeyLayoutData))
    {
      // What the key of the 1 types without Shift
      UInt32 deadKeys{};
      UniChar typed[4]{};
      UniCharCount count{};
      const auto status = UCKeyTranslate(
          reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(data)), kVK_ANSI_1,
          kUCKeyActionDown, 0, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &deadKeys,
          4, &count, typed);
      if(status == noErr && count > 0)
        res = typed[0] != u'1';
    }
    CFRelease(source);
    return res;
  }
}
}
