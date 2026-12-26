#pragma once
#include <ossia/detail/json.hpp>

namespace score
{
//! For reading back what score wrote: doubles are written as their shortest
//! exact text, which rapidjson's default number parsing rounds one ULP off
//! for about one in twelve values.
inline constexpr unsigned jsonParseFlags
    = rapidjson::kParseDefaultFlags | rapidjson::kParseFullPrecisionFlag;
}
