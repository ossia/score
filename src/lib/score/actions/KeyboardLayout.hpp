#pragma once
#include <score_lib_base_export.h>

#include <optional>

namespace score
{
#if defined(__APPLE__)
/**
 * Whether a keyboard layout types digits with Shift, as AZERTY does.
 *
 * Asked of the layout itself: Qt only tells its language, and the Canadian or
 * Swiss French layouts, whose digits need no Shift, are then French as well.
 *
 * @param layout An input source's identifier, e.g. "com.apple.keylayout.French".
 *               The current layout if null.
 * @return Nothing if there is no such layout, or if it cannot tell.
 */
SCORE_LIB_BASE_EXPORT
std::optional<bool> layoutDigitsNeedShift(const char* layout = nullptr) noexcept;
#else
inline std::optional<bool> layoutDigitsNeedShift(const char* = nullptr) noexcept
{
  return std::nullopt;
}
#endif
}
