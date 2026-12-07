#pragma once
#include <ossia/network/common/parameter_properties.hpp>
#include <ossia/network/domain/domain_fwd.hpp>
#include <ossia/network/value/value.hpp>

#include <score_lib_state_export.h>

#include <optional>

class QMimeData;
class QString;

namespace score::mime
{
inline constexpr const char* value() noexcept
{
  return "application/x-score-value";
}
}

namespace State
{
//! The readable form of a value: what a text editor gets.
SCORE_LIB_STATE_EXPORT QString valueClipboardText(const ossia::value& v);

//! Puts v in mime: exactly, under score::mime::value(), and as text.
SCORE_LIB_STATE_EXPORT void setValueMimeData(QMimeData& mime, const ossia::value& v);

//! What text reads as: a value parseValue understands, else the text itself.
SCORE_LIB_STATE_EXPORT std::optional<ossia::value> parseValueText(const QString& text);

/**
 * @brief The value a clipboard holds: score's own value, or text. Nothing for
 * other score data (nodes, processes...) or empty text.
 */
SCORE_LIB_STATE_EXPORT std::optional<ossia::value>
valueFromMimeData(const QMimeData* mime);

/**
 * @brief v made into what a parameter holding `current` accepts: the same type
 * and, unless `mode` is FREE, inside `domain`. Nothing when it cannot be.
 */
SCORE_LIB_STATE_EXPORT std::optional<ossia::value> conformValue(
    ossia::value v, const ossia::value& current, const ossia::domain& domain,
    ossia::bounding_mode mode);

SCORE_LIB_STATE_EXPORT void copyValueToClipboard(const ossia::value& v);
SCORE_LIB_STATE_EXPORT std::optional<ossia::value> valueFromClipboard();
}
